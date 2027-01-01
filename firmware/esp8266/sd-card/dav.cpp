#include "dav.hpp"

#include "card.hpp"

namespace dav {
namespace {

constexpr char HEADERS[] =
    "DAV: 1, 2\r\nMS-Author-Via: DAV\r\nAllow: OPTIONS, GET, HEAD, PUT, DELETE, MKCOL, MOVE, PROPFIND, PROPPATCH, LOCK, UNLOCK\r\n";

// "/sd/Parts/a%20b.gcode": "Parts/a b.gcode". False: it is not on the card.
bool toPath(std::string_view url, std::string &path) {
  if (const size_t host = url.find("://"); host != url.npos) url.remove_prefix(std::min(url.find('/', host + 3), url.size()));
  constexpr size_t ROOT_SIZE = sizeof ROOT - 1;
  if (url.substr(0, ROOT_SIZE) != ROOT || (url.size() > ROOT_SIZE && url[ROOT_SIZE] != '/')) return false;
  const std::string decoded = decode(url.substr(ROOT_SIZE));
  path.clear();
  for (size_t at = 0; at < decoded.size();) {
    const size_t end = std::min(decoded.find('/', at), decoded.size());
    const std::string name = decoded.substr(at, end - at);
    at = end + 1;
    if (name.empty()) continue;
    if (name == "." || name == "..") return false;
    if (!path.empty()) path += '/';
    path += card::allowed(name);
  }
  return true;
}

// macOS leaves a "._part.gcode" next to every part.gcode, and a .DS_Store in every folder. They would fill the card, so it
// never sees them: to macOS it looks as if somebody deleted them.
bool isLitter(const std::string &path) { return path[path.find_last_of('/') + 1] == '.'; }

std::string encode(std::string_view path) {
  std::string out;
  for (const char c : path)
    if (isalnum(uint8_t(c)) || strchr("/-_.~", c))
      out += c;
    else {
      char hex[4];
      snprintf(hex, sizeof hex, "%%%02X", uint8_t(c));
      out += hex;
    }
  return out;
}

std::string httpDate(uint16_t date, uint16_t time) {
  const int year = 1980 + (date >> 9), month = std::max(1, std::min(12, date >> 5 & 15)), day = std::max(1, date & 31);
  const int m = month < 3 ? month + 12 : month, y = month < 3 ? year - 1 : year;
  const int weekday = (day + 13 * (m + 1) / 5 + y + y / 4 - y / 100 + y / 400) % 7;  // Zeller, 0: Saturday
  char text[40];
  snprintf(text, sizeof text, "%.3s, %02d %.3s %d %02d:%02d:%02d GMT", &"SatSunMonTueWedThuFri"[3 * weekday], day,
           &"JanFebMarAprMayJunJulAugSepOctNovDec"[3 * (month - 1)], year, time >> 11, time >> 5 & 63, (time & 31) * 2);
  return text;
}

std::string describe(const std::string &path, const card::Entry &entry) {
  std::string xml = "<D:response><D:href>" + std::string(ROOT) + "/" + encode(path) + (entry.folder && !path.empty() ? "/" : "") +
                    "</D:href><D:propstat><D:prop><D:resourcetype>" + (entry.folder ? "<D:collection/>" : "") + "</D:resourcetype>";
  if (!entry.folder) xml += "<D:getcontentlength>" + std::to_string(entry.size) + "</D:getcontentlength>";
  if (entry.date) xml += "<D:getlastmodified>" + httpDate(entry.date, entry.time) + "</D:getlastmodified>";
  return xml + "</D:prop><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>";
}

// Copies the entry of a path to found. Not found: an error, or empty.
bool find(const std::string &path, card::Entry &found, std::string &error) {
  found = {"", 0, 0, 0, true};
  if (path.empty() || card::knows(path, &found)) return true;
  const size_t slash = path.find_last_of('/');
  const std::string name = path.substr(slash + 1);
  bool any = false;
  error = card::list(slash == path.npos ? "" : path.substr(0, slash), [&](const card::Entry &entry) {
    if (!card::same(entry.name, name)) return;
    found = entry;
    found.name = "";  // the name does not live on
    any = true;
  });
  return any;
}

void answer(Request &request, const char *status, std::string_view body = "", const std::string &more = "") {
  request.answer(status, body.substr(0, 5) == "<?xml" ? "application/xml; charset=utf-8" : "text/plain", body, (HEADERS + more).c_str());
}

// True if there was no error.
bool answerChange(Request &request, const std::string &error, const char *success) {
  answer(request, error.empty() ? success : card::printerActive() ? "503 Service Unavailable" : "409 Conflict", error);
  return error.empty();
}

void missing(Request &request, const std::string &error) {
  answer(request, card::printerActive() ? "503 Service Unavailable" : "404 Not Found", error);
}

void properties(Request &request, const std::string &path) {
  card::Entry self;
  std::string error;
  if ((!path.empty() && isLitter(path)) || !find(path, self, error)) return missing(request, error);
  const std::string first = "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\">" + describe(path, self);
  constexpr char END[] = "</D:multistatus>";
  if (!self.folder || request.header("Depth") == "0") return answer(request, "207 Multi-Status", first + END);
  // A folder goes out while it is read, so nobody knows the size, and the end of the connection is the end of the list.
  std::string text = "HTTP/1.1 207 Multi-Status\r\nContent-Type: application/xml; charset=utf-8\r\nConnection: close\r\n";
  text += HEADERS;
  text += "\r\n" + first;
  const auto send = [&](size_t from) {
    if (text.size() < from) return;
    request.client.write(text.data(), text.size());
    text.clear();
  };
  error = card::list(path, [&](const card::Entry &entry) {
    text += describe(path.empty() ? entry.name : path + "/" + entry.name, entry);
    send(1000);
  });
  if (!error.empty()) return missing(request, error);  // it comes before the first entry, so nothing was sent
  text += END;
  send(0);
}

}  // namespace

bool handles(const Request &request) {
  std::string path;
  // Windows also asks at the top whether this is WebDAV at all.
  return toPath(request.path, path) || request.method == "OPTIONS";
}

bool serve(Request &request, const std::function<std::string(const std::string &, uint32_t)> &put,
           const std::function<void(const std::string &)> &get) {
  const std::string &method = request.method;
  std::string path;
  const bool onCard = toPath(request.path, path);
  if (method != "PUT") {  // which properties, or what kind of lock: the answer is always the same
    char rest[256];
    request.drain(rest, sizeof rest);
  }
  if (method == "OPTIONS") return answer(request, "200 OK"), false;
  if (!onCard) return answer(request, "404 Not Found"), false;
  if (foreign(request)) return answer(request, "403 Forbidden"), false;
  if (method == "PROPFIND") return properties(request, path), false;

  const bool litter = !path.empty() && isLitter(path);
  if (method == "GET" || method == "HEAD") {
    card::Entry entry;
    std::string error;
    if (litter || !find(path, entry, error))
      missing(request, error);
    else if (entry.folder)
      answer(request, "200 OK", "Open this address as a network drive");
    else if (method == "GET")
      get(path);
    else
      request.client.printf("HTTP/1.1 200 OK\r\nContent-Length: %u\r\n%s\r\n", entry.size, request.connection());
    return false;
  }
  // There is nothing to lock: one request is served at a time. But macOS and Windows only write to a drive with locks.
  if (method == "LOCK") {
    constexpr char TOKEN[] = "opaquelocktoken:6d61726c-696e-4b00-8000-000000000001";
    answer(request, "200 OK",
           std::string("<?xml version=\"1.0\" encoding=\"utf-8\"?><D:prop xmlns:D=\"DAV:\"><D:lockdiscovery><D:activelock>"
                       "<D:locktype><D:write/></D:locktype><D:lockscope><D:exclusive/></D:lockscope><D:depth>0</D:depth>"
                       "<D:timeout>Second-600</D:timeout><D:locktoken><D:href>") +
               TOKEN + "</D:href></D:locktoken></D:activelock></D:lockdiscovery></D:prop>",
           std::string("Lock-Token: <") + TOKEN + ">\r\n");
    return false;
  }
  if (method == "UNLOCK") return answer(request, "204 No Content"), false;
  if (method == "PROPPATCH") {  // dates and the like: said to be done
    answer(request, "207 Multi-Status",
           "<?xml version=\"1.0\" encoding=\"utf-8\"?><D:multistatus xmlns:D=\"DAV:\"><D:response><D:href>" + std::string(ROOT) + "/" +
               encode(path) + "</D:href><D:propstat><D:prop/><D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response></D:multistatus>");
    return false;
  }
  if (path.empty()) return answer(request, "403 Forbidden", "Not the whole card"), false;

  if (method == "PUT") {
    if (litter) {
      char rest[256];
      request.drain(rest, sizeof rest);
      return answer(request, "201 Created"), false;
    }
    // macOS sends files in chunks, and their size like this.
    const uint32_t size = request.chunked ? strtoul(request.header("X-Expected-Entity-Length").c_str(), nullptr, 10) : request.left;
    return answerChange(request, put(path, size), "201 Created") && card::inMainFolder(path);
  }
  if (method == "DELETE") return litter ? (answer(request, "204 No Content"), false) : answerChange(request, card::remove(path), "204 No Content") && card::inMainFolder(path);
  if (method == "MKCOL") return answerChange(request, litter ? "Not this name" : card::makeFolder(path), "201 Created") && card::inMainFolder(path);
  if (method == "MOVE") {
    std::string to;
    if (!toPath(request.header("Destination"), to) || to.empty()) return answer(request, "400 Bad Request"), false;
    // Nobody kept its data. Only macOS moves such a file to another name of that kind. Others save a file this way and then
    // give it its real name: they have to know that it is not there.
    if (litter) return answer(request, isLitter(to) ? "201 Created" : "404 Not Found"), false;
    card::Entry there;
    std::string error;
    if (request.header("Overwrite") == "F" && !card::same(path, to) && find(to, there, error))
      return answer(request, "412 Precondition Failed"), false;
    return answerChange(request, card::rename(path, to), "201 Created") && (card::inMainFolder(path) || card::inMainFolder(to));
  }
  return answer(request, "405 Method Not Allowed"), false;
}

}  // namespace dav
