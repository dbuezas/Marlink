#include "acks.hpp"

#include <atomic>
#include <cstdint>

#include "esp_netif.h"
extern "C" {
#include "lwip/api.h"
#include "lwip/priv/sockets_priv.h"
#include "lwip/priv/tcp_priv.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
}

constexpr int PACKETS = 16;      // for one acknowledgement
constexpr uint32_t PATIENCE_MS = 2;  // for less than that, when no more come
// Room is only given back early while less than this is waiting to be read. So a slow printer still slows the sender
// down, and at most this much more memory than the TCP window is in use.
constexpr int32_t MOST_UNREAD = 20000;

// All of this belongs to lwIP's task, except unread.
static tcp_pcb *connection;
static tcp_recv_fn original;
static int packets;
static bool waiting;
static std::atomic<int32_t> unread;

static void acknowledge(void *) {
  waiting = false;
  if (!packets) return;
  packets = 0;
  // The connection may have broken meanwhile, and its memory is gone then.
  for (tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next)
    if (pcb == connection) {
      tcp_ack_now(pcb);
      tcp_output(pcb);
      return;
    }
}

static err_t received(void *argument, tcp_pcb *pcb, pbuf *data, err_t error) {
  const u16_t size = data ? data->tot_len : 0;  // data is gone after the next line
  const err_t result = original(argument, pcb, data, error);
  if (!size || result != ERR_OK || pcb != connection) return result;
  if (unread.fetch_add(size) + size < MOST_UNREAD) tcp_recved(pcb, size);
  if (++packets >= PACKETS || pcb->ooseq) {  // after a gap, the sender needs to know at once
    packets = 0;
    tcp_ack_now(pcb);
  } else {
    tcp_clear_flags(pcb, TF_ACK_NOW);
    tcp_set_flags(pcb, TF_ACK_DELAY);
    if (!waiting) {
      waiting = true;
      sys_timeout(PATIENCE_MS, acknowledge, nullptr);
    }
  }
  return result;
}

static esp_err_t start(void *socket) {
  const lwip_sock *const sock = lwip_socket_dbg_get_socket(*static_cast<int *>(socket));
  tcp_pcb *const pcb = sock && sock->conn ? sock->conn->pcb.tcp : nullptr;
  if (!pcb || !pcb->recv) return ESP_FAIL;
  connection = pcb;
  original = pcb->recv;
  packets = 0;
  unread = int32_t(TCP_WND_MAX(pcb)) - int32_t(pcb->rcv_wnd);
  tcp_recv(pcb, received);
  return ESP_OK;
}

static esp_err_t stop(void *) {
  for (tcp_pcb *pcb = tcp_active_pcbs; pcb; pcb = pcb->next)
    if (pcb == connection && pcb->recv == received) tcp_recv(pcb, original);
  acknowledge(nullptr);
  sys_untimeout(acknowledge, nullptr);
  connection = nullptr;
  return ESP_OK;
}

FastReceive::FastReceive(int socket) { esp_netif_tcpip_exec(start, &socket); }
FastReceive::~FastReceive() { esp_netif_tcpip_exec(stop, nullptr); }
// lwIP gives the room back a second time when the data is read, but never more than the whole window.
void FastReceive::read(size_t size) { unread -= size; }
