// SPDX-License-Identifier: GPL-2.0-or-later
#include "health_http.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace now {

namespace {

// The page: polls /health once a second. Every number shown is from the last
// second, except where the label says otherwise.
const char kPage[] = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Link health</title>
<style>
:root{--bg:#f6f7f9;--fg:#1d2330;--mute:#677085;--card:#fff;--line:#dfe3ea;
--good:#1f8a4c;--warn:#b7791f;--bad:#c53030}
@media (prefers-color-scheme:dark){:root{--bg:#12151b;--fg:#e6e9ef;--mute:#9aa3b5;
--card:#1b2029;--line:#2b3240;--good:#48bb78;--warn:#ecc94b;--bad:#fc8181}}
body{margin:0;background:var(--bg);color:var(--fg);font:15px/1.4 system-ui,sans-serif}
main{max-width:880px;margin:0 auto;padding:16px}
h1{font-size:18px;margin:0 0 12px}
.top{display:flex;gap:12px;align-items:center;flex-wrap:wrap;margin-bottom:12px}
.badge{font-weight:700;padding:6px 14px;border-radius:999px;color:#fff;text-transform:uppercase}
.good{background:var(--good)}.degraded{background:var(--warn)}.down{background:var(--bad)}.stale{background:var(--mute)}
.why{color:var(--mute)}
.grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(180px,1fr));gap:10px}
.c{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:10px}
.c b{display:block;font-size:22px;font-variant-numeric:tabular-nums}
.c span{color:var(--mute);font-size:13px}
pre{background:var(--card);border:1px solid var(--line);border-radius:8px;padding:10px;
overflow:auto;font-size:12px;max-height:40vh}
</style></head><body><main>
<h1>Link health</h1>
<div class="top"><span id="v" class="badge stale">waiting</span><span id="why" class="why"></span></div>
<div class="grid" id="g"></div>
<p class="why">Raw report (<a href="/health">/health</a>):</p><pre id="raw"></pre>
</main><script>
const cards=[
 ["Link","",r=>r.link_up?"up":"down"],
 ["Video sent, delivered/s","",r=>r.health.tx_delivered],
 ["Sent, lost/s","",r=>r.health.tx_lost],
 ["Airings per frame","TX reports",r=>r.health.airings_per_frame?r.health.airings_per_frame.toFixed(2):"–"],
 ["Dropped in the chip/s","retry limit or lifetime",r=>r.health.chip_drops],
 ["Dropped before the radio/s","deadline or full queue",r=>r.health.host_drops],
 ["Sent blind (total)","while down, D23",r=>r.tx.blind],
 ["Video received/s","",r=>r.health.rx_video],
 ["Received, lost/s","gaps in the peer's counter",r=>r.health.rx_lost],
 ["Peer RSSI","dBm, this second",r=>r.health.rssi_dbm?r.health.rssi_dbm.toFixed(1):"–"],
 ["Longest receipt gap","ms, this second",r=>r.rcpt.gap_max_ms.toFixed(0)],
 ["Uptime","s",r=>r.t]];
const g=document.getElementById("g");
g.innerHTML=cards.map((c,i)=>`<div class="c"><b id="c${i}">–</b><span>${c[0]}${c[1]?" · "+c[1]:""}</span></div>`).join("");
let last=0;
async function tick(){
 try{const r=await (await fetch("/health",{cache:"no-store"})).json();
  if(r.health){last=Date.now();
   const v=document.getElementById("v");v.textContent=r.health.verdict;v.className="badge "+r.health.verdict;
   document.getElementById("why").textContent=r.health.reasons.join(", ");
   cards.forEach((c,i)=>{try{document.getElementById("c"+i).textContent=c[2](r)}catch(e){}});
   document.getElementById("raw").textContent=JSON.stringify(r,null,1);}
 }catch(e){}
 if(Date.now()-last>3000){const v=document.getElementById("v");v.textContent="no report";v.className="badge stale";}
}
tick();setInterval(tick,1000);
</script></body></html>
)HTML";

void reply(int c, const char* status, const char* type, const std::string& body) {
  std::string h = std::string("HTTP/1.1 ") + status + "\r\nContent-Type: " + type +
                  "\r\nContent-Length: " + std::to_string(body.size()) +
                  "\r\nCache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n";
  h += body;
  size_t off = 0;
  while (off < h.size()) {
    const ssize_t n = ::send(c, h.data() + off, h.size() - off, MSG_NOSIGNAL);
    if (n <= 0) return;  // the client went away or timed out: drop it
    off += size_t(n);
  }
}

}  // namespace

bool HealthHttp::start(uint16_t port, std::string* err) {
  fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd_ < 0) {
    if (err) *err = std::string("socket: ") + std::strerror(errno);
    return false;
  }
  const int one = 1;
  ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(port);
  a.sin_addr.s_addr = htonl(INADDR_ANY);
  if (::bind(fd_, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || ::listen(fd_, 4) != 0) {
    if (err) *err = "port " + std::to_string(port) + ": " + std::strerror(errno);
    ::close(fd_);
    fd_ = -1;
    return false;
  }
  th_ = std::thread([this] { serve(); });
  return true;
}

void HealthHttp::publish(std::string json) {
  std::lock_guard<std::mutex> lk(mu_);
  json_ = std::move(json);
}

void HealthHttp::stop() {
  stop_ = true;
  if (th_.joinable()) th_.join();
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

void HealthHttp::serve() {
  while (!stop_) {
    pollfd p{fd_, POLLIN, 0};
    if (::poll(&p, 1, 200) <= 0) continue;  // also how stop() is noticed
    const int c = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (c < 0) continue;
    const timeval tv{0, 200000};  // 200 ms each way: a slow client is dropped
    ::setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ::setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    char req[1024];
    const ssize_t n = ::recv(c, req, sizeof req - 1, 0);
    if (n > 0) {
      req[n] = 0;
      if (std::strncmp(req, "GET /health", 11) == 0) {
        std::string body;
        {
          std::lock_guard<std::mutex> lk(mu_);
          body = json_;
        }
        reply(c, "200 OK", "application/json", body);
      } else if (std::strncmp(req, "GET / ", 6) == 0) {
        reply(c, "200 OK", "text/html; charset=utf-8", kPage);
      } else {
        reply(c, "404 Not Found", "text/plain", "not found\n");
      }
    }
    ::close(c);
  }
}

}  // namespace now
