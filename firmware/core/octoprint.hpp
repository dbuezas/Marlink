// The part of OctoPrint's API that Home Assistant's own OctoPrint integration and slicers use. It only translates: the
// state comes from the core, and commands go the same way as those of the dashboard.
#pragma once
#include <string>
#include <string_view>

namespace marlink {

class Marlink;

struct Response {
  int status;
  std::string json;  // empty: no body
  std::string location;
};

Response octoprint(Marlink &core, std::string_view method, std::string_view path, std::string_view body);

}  // namespace marlink
