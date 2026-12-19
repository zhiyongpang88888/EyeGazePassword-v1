#include "NetBridge.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#endif

namespace {

// 手机远程页面：单文件、无外部依赖，横竖屏都能用。
// 桌面端主循环负责推送状态；页面只做轮询和发指令。
const char kRemoteHtml[] = R"NETHTML(<!doctype html>
<html lang="zh-CN"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>眼神密码 · 手机远程端</title>
<style>
*{box-sizing:border-box}
body{margin:0;background:#0e1116;color:#e6edf3;font-family:system-ui,-apple-system,"Microsoft YaHei",sans-serif}
#top{display:flex;flex-wrap:wrap;gap:6px;align-items:center;padding:8px 12px;background:#161b22;border-bottom:1px solid #30363d}
#top b{font-size:15px;margin-right:6px}
.badge{font-size:12px;padding:2px 8px;border-radius:10px;background:#21262d;border:1px solid #30363d}
.badge.on{background:#123d1f;border-color:#2ea043;color:#7ee787}
.badge.warn{background:#3d2e12;border-color:#d29922;color:#f2cc60}
#main{display:flex;flex-wrap:wrap;gap:10px;padding:10px}
.cam{position:relative;flex:1 1 330px;min-width:300px;background:#000;border-radius:10px;overflow:hidden;border:1px solid #30363d;min-height:220px}
.cam img{display:block;width:100%;height:100%;object-fit:contain;background:#000}
#offline{position:absolute;left:0;right:0;top:45%;text-align:center;color:#8b949e;font-size:13px}
.side{flex:1 1 300px;min-width:280px;display:flex;flex-direction:column;gap:8px}
.pin{font-size:22px;letter-spacing:4px;font-weight:700;color:#f2cc60;text-align:center;padding:4px}
.grid{display:grid;grid-template-columns:repeat(3,1fr);gap:4px}
.cell{position:relative;padding:8px 0;text-align:center;font-size:24px;font-weight:700;border:1px solid #30363d;border-radius:8px;background:#161b22;color:#c9d1d9;overflow:hidden}
.cell.hot{border-color:#2ea043;background:#123d1f;color:#7ee787}
.cell .bar{position:absolute;left:0;top:0;height:4px;background:#f2cc60;width:0}
.pad{display:grid;grid-template-columns:repeat(3,1fr);gap:5px}
button{font-size:14px;padding:9px 6px;border-radius:8px;border:1px solid #30363d;background:#21262d;color:#e6edf3;font-family:inherit}
button:active{background:#30363d}
button.primary{border-color:#2ea043;color:#7ee787}
button.danger{border-color:#da3633;color:#ff7b72}
.btns{display:grid;grid-template-columns:repeat(3,1fr);gap:5px}
.info{font-size:12px;color:#8b949e;line-height:1.5;word-break:break-all}
</style></head><body>
<div id="top">
  <b>眼神密码 · 手机端</b>
  <span class="badge" id="bConn">连接中</span>
  <span class="badge" id="bMode">模式</span>
  <span class="badge" id="bCalib">标定</span>
  <span class="badge" id="bFilter">滤波</span>
  <span class="badge" id="bState">待机</span>
</div>
<div id="main">
  <div class="cam">
    <img id="frame" alt="电脑端画面">
    <div id="offline">等待电脑端画面…</div>
  </div>
  <div class="side">
    <div class="pin" id="pin">PIN ____</div>
    <div class="grid" id="grid"></div>
    <div class="btns">
      <button class="primary" onclick="cmd('mode')">切换 演示/密码</button>
      <button onclick="cmd('reset')">重置密码</button>
      <button onclick="cmd('recenter')">重取零位</button>
      <button class="primary" onclick="cmd('calib')">开始标定</button>
      <button onclick="cmd('calib_cancel')">取消标定</button>
      <button class="danger" onclick="cmd('calib_clear')">清除标定</button>
      <button onclick="cmd('filter')">切换滤波</button>
      <button onclick="cmd('blink')">眨眼确认</button>
      <button onclick="cmd('control')">融合/眼/头</button>
    </div>
    <div class="pad" id="pad"></div>
    <div class="info" id="info">请输入电脑控制台打印的地址，例如 http://192.168.1.10:8765/</div>
  </div>
</div>
<script>
const $=id=>document.getElementById(id);
const cells=[],pad=[];
for(let r=0;r<3;r++)for(let c=0;c<3;c++){
  const d=document.createElement('div');d.className='cell';d.innerHTML='<span class="bar"></span>'+(r*3+c+1);
  $('grid').appendChild(d);cells.push(d);
  const b=document.createElement('button');b.textContent=String(r*3+c+1);
  b.onclick=()=>cmd('digit'+(r*3+c+1));$('pad').appendChild(b);
}
function cmd(c){fetch('/api/cmd?c='+encodeURIComponent(c),{cache:'no-store'}).catch(()=>{});}
let alive=false;
async function poll(){
  try{
    const r=await fetch('/api/status',{cache:'no-store'});
    const s=await r.json();
    alive=true;
    $('bConn').textContent='已连接 '+s.fps.toFixed(0)+' fps';
    $('bConn').className='badge on';
    $('bMode').textContent=s.mode==='password'?'密码模式':'视线演示';
    $('bMode').className='badge '+(s.mode==='password'?'on':'');
    $('bCalib').textContent='标定 '+s.calib.state;
    $('bCalib').className='badge '+(s.calib.state==='AUTO'?'warn':'on');
    $('bFilter').textContent=s.filter+(s.blinkEnabled?' · 眨眼开':'');
    $('bFilter').className='badge';
    $('pin').textContent='PIN '+s.pin;
    for(let i=0;i<9;i++){
      const r=Math.floor(i/3),c=i%3;
      const hot=s.stable&&r===s.cell[0]&&c===s.cell[1];
      cells[i].className='cell'+(hot?' hot':'');
      cells[i].querySelector('.bar').style.width=hot?(100*s.progress/s.dwell).toFixed(1)+'%':'0';
    }
    let st='待机';
    if(s.calibrating) st='标定 '+(s.calib.head?'头部 ':'眼睛 ')+(s.calib.step+1)+'/'+s.calib.total+' '+Math.round(s.calib.progress*100)+'%';
    else if(s.stable) st='凝视格子 '+(s.cell[0]*3+s.cell[1]+1)+' '+Math.round(100*s.progress/s.dwell)+'%';
    else if(s.face) st='已检测到人脸';
    else st='未检测到人脸';
    if(s.pw===1) st='ACCESS GRANTED';
    else if(s.pw===2) st='WRONG PASSWORD';
    $('bState').textContent=st;
    $('bState').className='badge '+(s.pw===1?'on':(s.pw===2||!s.face?'warn':''));
    $('info').textContent='控制:'+s.control+'  视线:('+s.gaze[0].toFixed(2)+','+s.gaze[1].toFixed(2)+')  眼:'+s.pupils+'/'+s.eyes+'  第 '+s.frame+' 帧';
    $('offline').style.display='none';
  }catch(e){
    if(alive){alive=false;$('bConn').textContent='连接断开';$('bConn').className='badge warn';$('offline').style.display='block';}
  }
}
let loading=false;
function refreshFrame(){
  if(loading) return;
  loading=true;
  const im=new Image();
  im.onload=()=>{$('frame').src=im.src;loading=false;setTimeout(refreshFrame,120);};
  im.onerror=()=>{loading=false;setTimeout(refreshFrame,500);};
  im.src='/frame.jpg?t='+Date.now();
}
setInterval(poll,250);poll();refreshFrame();
</script></body></html>)NETHTML";

#ifdef _WIN32
std::string urlDecode(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        char ch = s[i];
        if (ch == '+') {
            out.push_back(' ');
        } else if (ch == '%' && i + 2 < s.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            int a = hex(s[i + 1]), b = hex(s[i + 2]);
            if (a >= 0 && b >= 0) {
                out.push_back((char)(a * 16 + b));
                i += 2;
            } else {
                out.push_back(ch);
            }
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

std::string queryParam(const std::string& target, const char* key)
{
    size_t q = target.find('?');
    if (q == std::string::npos) return "";
    std::string keyEq = std::string(key) + "=";
    size_t pos = q + 1;
    while (pos < target.size()) {
        size_t amp = target.find('&', pos);
        std::string part = target.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        if (part.compare(0, keyEq.size(), keyEq) == 0)
            return urlDecode(part.substr(keyEq.size()));
        if (amp == std::string::npos) break;
        pos = amp + 1;
    }
    return "";
}

bool validCommand(const std::string& c)
{
    if (c == "mode" || c == "reset" || c == "recenter" ||
        c == "calib" || c == "calib_cancel" || c == "calib_clear" ||
        c == "filter" || c == "blink" || c == "control" || c == "voice")
        return true;
    return c.size() == 6 && c.compare(0, 5, "digit") == 0 && c[5] >= '1' && c[5] <= '9';
}

void sendAll(SOCKET s, const char* data, size_t len)
{
    size_t off = 0;
    while (off < len) {
        int n = send(s, data + off, (int)std::min<size_t>(len - off, 65536), 0);
        if (n <= 0) break;
        off += (size_t)n;
    }
}

void respond(SOCKET s, int code, const char* type, const std::string& body)
{
    const char* reason = code == 200 ? "OK" : (code == 404 ? "Not Found" : "Service Unavailable");
    char head[256];
    std::snprintf(head, sizeof(head),
                  "HTTP/1.1 %d %s\r\n"
                  "Content-Type: %s\r\n"
                  "Content-Length: %zu\r\n"
                  "Cache-Control: no-store\r\n"
                  "Access-Control-Allow-Origin: *\r\n"
                  "Connection: close\r\n\r\n",
                  code, reason, type, body.size());
    sendAll(s, head, std::strlen(head));
    sendAll(s, body.data(), body.size());
}
#endif

} // namespace

struct NetBridge::Impl {
#ifdef _WIN32
    std::atomic<bool> running{false};
    SOCKET listenSock = INVALID_SOCKET;
    int port = 0;
    bool wsaOk = false;
    std::thread th;

    mutable std::mutex mtx;
    std::condition_variable cv;
    NetStatus status;
    std::vector<std::string> commands;
    std::vector<unsigned char> jpeg;
    bool frameRequested = false;
    bool frameReady = false;

    std::string statusJson() const
    {
        char buf[2048];
        std::snprintf(buf, sizeof(buf),
            "{\"ok\":true,\"frame\":%d,\"fps\":%.1f,\"face\":%s,\"eyes\":%d,\"pupils\":%d,"
            "\"gaze\":[%.3f,%.3f],\"raw\":[%.3f,%.3f],\"cell\":[%d,%d],\"stable\":%s,"
            "\"progress\":%d,\"dwell\":%d,\"mode\":\"%s\",\"pin\":\"%s\",\"pw\":%d,"
            "\"blinkEnabled\":%s,\"blink\":%s,\"filter\":\"%s\",\"control\":\"%s\","
            "\"calibrating\":%s,\"calib\":{\"head\":%s,\"preparing\":%s,\"step\":%d,"
            "\"total\":%d,\"progress\":%.3f,\"state\":\"%s\",\"rms\":%.3f,\"grid\":%s}}",
            status.frameNo, status.fps,
            status.faceFound ? "true" : "false", status.eyes, status.pupils,
            status.gaze.x, status.gaze.y, status.rawCtl.x, status.rawCtl.y,
            status.cellR, status.cellC, status.stable ? "true" : "false",
            status.progress, status.dwellFrames,
            status.passwordMode ? "password" : "demo",
            status.pinMask.c_str(), status.pwState,
            status.blinkEnabled ? "true" : "false", status.blinkEvent ? "true" : "false",
            status.filter.c_str(), status.control.c_str(),
            status.calibrating ? "true" : "false",
            status.calibHeadPhase ? "true" : "false",
            status.calibPreparing ? "true" : "false",
            status.calibStep, status.calibTotal, status.calibProgress,
            status.calibState.c_str(), status.calibRms,
            status.eyeGridValid ? "true" : "false");
        return std::string(buf);
    }

    void handleClient(SOCKET c)
    {
        DWORD timeoutMs = 1500;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (const char*)&timeoutMs, sizeof(timeoutMs));

        std::string req;
        char tmp[2048];
        while (req.size() < 16384) {
            int n = recv(c, tmp, (int)sizeof(tmp), 0);
            if (n <= 0) break;
            req.append(tmp, (size_t)n);
            if (req.find("\r\n\r\n") != std::string::npos) break;
        }
        if (req.empty()) return;

        size_t eol = req.find("\r\n");
        std::string line = req.substr(0, eol == std::string::npos ? req.size() : eol);
        size_t sp1 = line.find(' ');
        size_t sp2 = (sp1 == std::string::npos) ? std::string::npos : line.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos) return;
        std::string target = line.substr(sp1 + 1, sp2 - sp1 - 1);
        size_t qm = target.find('?');
        std::string path = target.substr(0, qm);

        if (path == "/" || path == "/index.html") {
            respond(c, 200, "text/html; charset=utf-8", std::string(kRemoteHtml));
            return;
        }
        if (path == "/api/status") {
            std::string js;
            {
                std::lock_guard<std::mutex> lk(mtx);
                js = statusJson();
            }
            respond(c, 200, "application/json; charset=utf-8", js);
            return;
        }
        if (path == "/api/cmd") {
            std::string cmd = queryParam(target, "c");
            if (cmd.empty()) cmd = queryParam(target, "cmd");
            if (!validCommand(cmd)) {
                respond(c, 200, "application/json", "{\"ok\":false,\"error\":\"bad command\"}");
                return;
            }
            {
                std::lock_guard<std::mutex> lk(mtx);
                if (commands.size() < 64) commands.push_back(cmd);
            }
            respond(c, 200, "application/json", "{\"ok\":true}");
            return;
        }
        if (path == "/frame.jpg") {
            std::vector<unsigned char> body;
            {
                std::unique_lock<std::mutex> lk(mtx);
                frameReady = false;
                frameRequested = true;
                bool got = cv.wait_for(lk, std::chrono::milliseconds(900),
                                       [&] { return frameReady || !running.load(); });
                if (got && frameReady && !jpeg.empty()) {
                    body = jpeg;
                    frameReady = false;
                }
                frameRequested = false;
            }
            if (body.empty()) {
                respond(c, 503, "text/plain", "frame not ready");
            } else {
                const char* hdr =
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: image/jpeg\r\n"
                    "Cache-Control: no-store\r\n"
                    "Access-Control-Allow-Origin: *\r\n"
                    "Connection: close\r\n";
                char lenLine[64];
                std::snprintf(lenLine, sizeof(lenLine), "Content-Length: %zu\r\n\r\n", body.size());
                std::string head = std::string(hdr) + lenLine;
                sendAll(c, head.data(), head.size());
                sendAll(c, (const char*)body.data(), body.size());
            }
            return;
        }
        respond(c, 404, "text/plain", "not found");
    }

    void acceptLoop()
    {
        while (running.load()) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(listenSock, &fds);
            timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 200000;
            int r = select(0, &fds, nullptr, nullptr, &tv);
            if (r <= 0) continue;
            SOCKET c = accept(listenSock, nullptr, nullptr);
            if (c == INVALID_SOCKET) continue;
            handleClient(c);
            closesocket(c);
        }
    }
#else
    std::atomic<bool> running{false};
    int port = 0;
    mutable std::mutex mtx;
    NetStatus status;
    std::vector<std::string> commands;
#endif
};

NetBridge::NetBridge() : impl_(new Impl()) {}

NetBridge::~NetBridge()
{
    stop();
}

bool NetBridge::start(int port)
{
#ifdef _WIN32
    if (impl_->running.load()) return true;

    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::cout << "[NET] WSAStartup failed; network bridge disabled\n" << std::flush;
        return false;
    }
    impl_->wsaOk = true;

    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) {
        std::cout << "[NET] socket() failed; network bridge disabled\n" << std::flush;
        WSACleanup();
        impl_->wsaOk = false;
        return false;
    }

    sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((u_short)port);
    if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        std::cout << "[NET] port " << port << " unavailable (error "
                  << WSAGetLastError() << "); network bridge disabled\n" << std::flush;
        closesocket(s);
        WSACleanup();
        impl_->wsaOk = false;
        return false;
    }
    if (listen(s, SOMAXCONN) == SOCKET_ERROR) {
        std::cout << "[NET] listen() failed; network bridge disabled\n" << std::flush;
        closesocket(s);
        WSACleanup();
        impl_->wsaOk = false;
        return false;
    }

    if (port == 0) {
        sockaddr_in bound;
        int blen = (int)sizeof(bound);
        if (getsockname(s, (sockaddr*)&bound, &blen) == 0)
            port = ntohs(bound.sin_port);
    }

    impl_->listenSock = s;
    impl_->port = port;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->commands.clear();
        impl_->frameRequested = false;
        impl_->frameReady = false;
        impl_->jpeg.clear();
    }
    impl_->running.store(true);
    impl_->th = std::thread([this] { impl_->acceptLoop(); });

    std::cout << "[NET] HTTP bridge listening on port " << impl_->port << "\n";
    std::vector<std::string> urls = localUrls();
    for (size_t i = 0; i < urls.size(); ++i)
        std::cout << "[NET]   phone URL: " << urls[i] << "\n";
    if (urls.empty())
        std::cout << "[NET]   phone URL: http://<this-pc-ip>:" << impl_->port << "/\n";
    std::cout << std::flush;
    return true;
#else
    (void)port;
    return false;
#endif
}

void NetBridge::stop()
{
#ifdef _WIN32
    if (!impl_) return;
    bool wasRunning = impl_->running.exchange(false);
    if (wasRunning) {
        impl_->cv.notify_all();
        if (impl_->th.joinable()) impl_->th.join();
    }
    if (impl_->listenSock != INVALID_SOCKET) {
        closesocket(impl_->listenSock);
        impl_->listenSock = INVALID_SOCKET;
    }
    if (impl_->wsaOk) {
        WSACleanup();
        impl_->wsaOk = false;
    }
#endif
}

bool NetBridge::running() const
{
    return impl_ && impl_->running.load();
}

int NetBridge::port() const
{
    return impl_ ? impl_->port : 0;
}

void NetBridge::publishStatus(const NetStatus& s)
{
    if (!impl_) return;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    impl_->status = s;
}

void NetBridge::serviceFrame(const cv::Mat& canvas)
{
#ifdef _WIN32
    if (!impl_ || !impl_->running.load() || canvas.empty()) return;
    bool need = false;
    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        need = impl_->frameRequested && !impl_->frameReady;
    }
    if (!need) return;

    std::vector<unsigned char> buf;
    const std::vector<int> params = { cv::IMWRITE_JPEG_QUALITY, 72 };
    if (!cv::imencode(".jpg", canvas, buf, params) || buf.empty()) return;

    {
        std::lock_guard<std::mutex> lk(impl_->mtx);
        impl_->jpeg.swap(buf);
        impl_->frameReady = true;
    }
    impl_->cv.notify_all();
#else
    (void)canvas;
#endif
}

std::vector<std::string> NetBridge::takeCommands()
{
    std::vector<std::string> out;
    if (!impl_) return out;
    std::lock_guard<std::mutex> lk(impl_->mtx);
    out.swap(impl_->commands);
    return out;
}

std::vector<std::string> NetBridge::localUrls() const
{
    std::vector<std::string> urls;
#ifdef _WIN32
    if (!impl_ || impl_->port <= 0) return urls;
    char host[256] = {};
    if (gethostname(host, sizeof(host)) != 0) return urls;
    addrinfo hints;
    std::memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    if (getaddrinfo(host, nullptr, &hints, &res) != 0) return urls;
    for (addrinfo* p = res; p; p = p->ai_next) {
        char ip[64] = {};
        sockaddr_in* sa = (sockaddr_in*)p->ai_addr;
        if (inet_ntop(AF_INET, &sa->sin_addr, ip, sizeof(ip))) {
            if (std::strncmp(ip, "127.", 4) != 0) {
                std::string u = "http://" + std::string(ip) + ":" + std::to_string(impl_->port) + "/";
                if (std::find(urls.begin(), urls.end(), u) == urls.end())
                    urls.push_back(u);
            }
        }
    }
    freeaddrinfo(res);
    // 本机回环放最后，方便无网卡时仍能测试
    urls.push_back("http://127.0.0.1:" + std::to_string(impl_->port) + "/");
#else
    if (impl_ && impl_->port > 0)
        urls.push_back("http://127.0.0.1:" + std::to_string(impl_->port) + "/");
#endif
    return urls;
}
