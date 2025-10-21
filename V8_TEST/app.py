# app.py — Giao diện sáng + hiệu ứng, proxy stream tái mã hóa từ /jpg
# pip install flask requests
# python app.py  -> http://localhost:8080

from flask import Flask, render_template_string, request, redirect, url_for, session, jsonify, Response, make_response
import requests, time

app = Flask(__name__)
app.secret_key = "dev-secret-key"

# ==== cấu hình ESP ====
ESP_HOST   = "http://192.168.1.12"      # IP ESP32-CAM
ESP_TOKEN  = "changeme"
ESP_JPG    = f"{ESP_HOST}/jpg"

# ==== tài khoản demo ====
DEMO_USER = "user"
DEMO_PASS = "123456"

# ========= TEMPLATES =========

LOGIN_HTML = """
<!doctype html><html lang="vi">
<head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Đăng nhập</title>
<style>
:root{
  --bg:#eef2f7; --card:#ffffff; --ink:#0f172a; --muted:#6b7280; --brand:#2563eb; --brand2:#22c55e; --ring:rgba(37,99,235,.3);
}
*{box-sizing:border-box} html,body{height:100%}
body{
  margin:0; font-family:ui-sans-serif,system-ui,Segoe UI,Roboto,Helvetica,Arial;
  color:var(--ink); background:radial-gradient(1200px 600px at 20% -10%, #dbeafe 0, transparent 60%), radial-gradient(1000px 800px at 120% 20%, #dcfce7 0, transparent 55%), var(--bg);
  display:flex; align-items:center; justify-content:center; padding:24px;
}
.card{
  width:380px; background:linear-gradient(180deg, #fff, #f8fafc);
  border:1px solid #e5e7eb; border-radius:20px; box-shadow:0 20px 60px rgba(15,23,42,.12);
  padding:28px; animation:pop .35s cubic-bezier(.2,.8,.2,1);
}
@keyframes pop{from{transform:translateY(12px); opacity:0} to{transform:none; opacity:1}}
h1{margin:0 0 8px; font-size:22px}
p{margin:0 0 18px; color:var(--muted)}
label{display:block; font-size:13px; color:#475569; margin:12px 0 6px}
input{
  width:100%; padding:12px 14px; border-radius:12px; border:1px solid #e5e7eb; outline:0; background:#fff;
  transition: box-shadow .2s, border-color .2s;
}
input:focus{border-color:#93c5fd; box-shadow:0 0 0 6px var(--ring)}
button{
  width:100%; margin-top:14px; padding:12px 14px; border:none; border-radius:12px; cursor:pointer; color:#fff; font-weight:700;
  background:linear-gradient(135deg, var(--brand), #4f46e5); box-shadow:0 8px 22px rgba(37,99,235,.35);
  transition: transform .08s ease, filter .2s ease;
}
button:hover{filter:brightness(1.05)}
button:active{transform:translateY(1px)}
.error{margin-top:12px; color:#ef4444; font-size:14px}
.hint{background:#f1f5f9; border:1px dashed #d1d5db; color:#475569; font-size:12px; padding:8px 10px; border-radius:10px; margin-bottom:10px}
</style>
</head>
<body>
  <form class="card" method="post" action="/login">
    <h1>Đăng nhập</h1>
    <p>Đi vào bảng điều khiển cửa thông minh.</p>
    <div class="hint">Tài khoản <b>user</b> • Mật khẩu <b>123456</b></div>
    <label>Tài khoản</label>
    <input name="username" placeholder="user" required autofocus />
    <label>Mật khẩu</label>
    <input name="password" type="password" placeholder="123456" required />
    <button type="submit">Vào hệ thống</button>
    {% if error %}<div class="error">{{error}}</div>{% endif %}
  </form>
</body></html>
"""

DASHBOARD_HTML = """
<!doctype html><html lang="vi"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Dashboard</title>
<style>
:root{
  --bg:#f6f7fb; --ink:#0f172a; --muted:#64748b; --card:#ffffff;
  --brand:#2563eb; --brand2:#16a34a; --warning:#f59e0b; --ring:rgba(37,99,235,.25);
}
*{box-sizing:border-box} html,body{height:100%}
body{
  margin:0; font-family:ui-sans-serif,system-ui,Segoe UI,Roboto,Helvetica,Arial; color:var(--ink);
  background:
    radial-gradient(80% 60% at 10% -10%, #dbeafe 0, transparent 60%),
    radial-gradient(90% 70% at 120% 10%, #e9d5ff 0, transparent 55%),
    var(--bg);
}
header{
  position:sticky; top:0; z-index:10; backdrop-filter:saturate(180%) blur(8px);
  background:linear-gradient(180deg, rgba(255,255,255,.9), rgba(255,255,255,.7));
  border-bottom:1px solid #e5e7eb; padding:14px 18px; display:flex; align-items:center; justify-content:space-between;
}
.brand{display:flex; align-items:center; gap:10px}
.logo{
  width:36px; height:36px; border-radius:10px; background:conic-gradient(from 180deg, #60a5fa, #a78bfa, #60a5fa);
  box-shadow:0 8px 24px rgba(37,99,235,.3), inset 0 0 20px rgba(255,255,255,.6);
}
h1{font-size:18px; margin:0}
.badge{color:#475569; background:#eef2ff; padding:4px 8px; font-size:12px; border-radius:999px; border:1px solid #dbeafe}

.wrap{max-width:1100px; margin:24px auto; padding:0 16px; display:grid; grid-template-columns: 1fr; gap:18px}
@media (min-width: 960px){ .wrap{ grid-template-columns: 420px 1fr; } }

.card{
  background:linear-gradient(180deg, #fff, #f8fafc); border:1px solid #e5e7eb; border-radius:18px;
  box-shadow:0 18px 50px rgba(15,23,42,.08); overflow:hidden; animation:pop .35s cubic-bezier(.2,.8,.2,1);
}
.card h2{margin:0; padding:16px 16px 0; font-size:16px}
.card .body{padding:16px}
@keyframes pop{from{transform:translateY(8px); opacity:0} to{transform:none; opacity:1}}

.toolbar{display:flex; flex-wrap:wrap; gap:10px}
.btn{
  display:inline-flex; align-items:center; gap:8px; padding:12px 14px; border:none; border-radius:12px; cursor:pointer; color:#fff; font-weight:700;
  background:linear-gradient(135deg, var(--brand), #4f46e5); box-shadow:0 10px 24px rgba(37,99,235,.35);
  transition:transform .08s ease, filter .2s ease, box-shadow .2s ease;
}
.btn:hover{filter:brightness(1.05); box-shadow:0 12px 30px rgba(37,99,235,.45)}
.btn:active{transform:translateY(1px)}
.btn.secondary{background:linear-gradient(135deg, #0ea5e9, #2563eb)}
.btn.success{background:linear-gradient(135deg, var(--brand2), #22c55e)}
.btn.warn{background:linear-gradient(135deg, #f59e0b, #ef4444)}

.controls{display:flex; gap:10px; align-items:center; flex-wrap:wrap}
.select{
  appearance:none; padding:10px 12px; border-radius:12px; border:1px solid #e5e7eb; background:#fff; color:#0f172a; font-weight:600;
  box-shadow:0 2px 0 rgba(2,6,23,.03);
}

.status{margin-top:10px; color:var(--muted); min-height:24px}

.viewer{padding:12px; background:#f1f5f9; border-top:1px solid #e5e7eb}
.stream{
  width:100%; max-width:860px; aspect-ratio: 4/3; background:#e5e7eb; border:1px solid #e2e8f0; border-radius:14px;
  box-shadow:inset 0 0 0 1px #fff, 0 12px 28px rgba(2,6,23,.08);
  display:none; object-fit:contain;
}
.helper{font-size:13px; color:#64748b}

.note li{margin:6px 0}

.toast{
  position:fixed; right:16px; bottom:16px; min-width:220px; max-width:70vw; z-index:50;
  background:#111827; color:#f9fafb; padding:12px 14px; border-radius:12px; box-shadow:0 12px 30px rgba(0,0,0,.25);
  opacity:0; transform:translateY(10px); pointer-events:none; transition:all .25s ease;
}
.toast.show{opacity:1; transform:none; pointer-events:auto}
.toast.ok{background:#065f46} .toast.err{background:#7f1d1d}
.toast.warn{background:#92400e}
.toast b{display:inline-block; margin-right:6px}
</style>
</head>
<body>
<header>
  <div class="brand">
    <div class="logo"></div>
    <div>
      <h1>Cửa thông minh</h1>
      <div class="badge">Xin chào {{username}}</div>
    </div>
  </div>
  <form method="post" action="/logout"><button class="btn warn" type="submit">Đăng xuất</button></form>
</header>

<div class="wrap">
  <div class="card">
    <h2>Điều khiển</h2>
    <div class="body">
      <div class="toolbar">
        <button id="btnOpen" class="btn success">Mở cửa</button>
        <button id="btnClose" class="btn">Đóng cửa</button>
        <button id="btnMonitor" class="btn secondary">Theo dõi</button>
        <button id="btnSnap" class="btn">Chụp 1 khung</button>
      </div>

      <div class="controls" style="margin-top:10px">
        <label for="fps" class="helper">FPS:</label>
        <select id="fps" class="select">
          <option value="5">5 fps</option>
          <option value="8" selected>8 fps</option>
          <option value="12">12 fps</option>
          <option value="15">15 fps</option>
          <option value="20">20 fps</option>
        </select>
        <span class="helper">Có thể hạ FPS nếu mạng yếu.</span>
      </div>

      <div id="status" class="status">Sẵn sàng.</div>
    </div>
    <div class="viewer">
      <img id="stream" class="stream" src="" alt="Live stream">
      <div id="hint" class="helper">Bấm <b>Theo dõi</b> để bật live. Dùng <b>Chụp 1 khung</b> nếu cần test nhanh.</div>
    </div>
  </div>

  <div class="card">
    <h2>Ghi chú</h2>
    <div class="body">
      <ul class="note">
        <li>Mở cửa: <code>{{esp}}/open?token=****</code></li>
        <li>Đóng cửa: <code>{{esp}}/close?token=****</code></li>
        <li>Live dùng proxy server tái mã hóa từ <code>{{jpg}}</code> để tránh lỗi chunked.</li>
      </ul>
      <div class="helper">Nếu servo quay làm nhiễu, stream vẫn giữ kết nối và tự hồi.</div>
    </div>
  </div>
</div>

<div id="toast" class="toast"><b>Thông báo:</b> <span id="toastMsg">...</span></div>

<script>
const $ = (s)=>document.querySelector(s);
const st = $("#status"), img = $("#stream"), hint = $("#hint"), fpsEl = $("#fps");
const toast = $("#toast"), toastMsg = $("#toastMsg");
let live = false;

function showToast(msg, type="ok"){
  toast.className = "toast show " + type;
  toastMsg.textContent = msg;
  setTimeout(()=>toast.classList.remove("show"), 2200);
}
async function post(u){
  st.textContent = "Đang gửi lệnh...";
  try{
    const r = await fetch(u, {method:"POST"});
    const j = await r.json();
    if(j.ok){ st.textContent = "Thành công."; showToast("Thao tác thành công", "ok"); }
    else { st.textContent = "Thất bại: " + (j.err || j.status || "unknown"); showToast("Thất bại: " + (j.err || j.status || "unknown"), "err"); }
  }catch(e){ st.textContent = "Lỗi: " + e; showToast("Lỗi: " + e, "err"); }
}

$("#btnOpen").addEventListener("click", ()=> post("/api/open"));
$("#btnClose").addEventListener("click", ()=> post("/api/close"));

$("#btnMonitor").addEventListener("click", ()=>{
  live = !live;
  if(live){
    const fps = encodeURIComponent(fpsEl.value);
    img.src = "/proxy/stream?fps=" + fps + "&ts=" + Date.now();
    img.style.display = "block";
    hint.textContent = "Đang xem camera...";
    showToast("Đã bật live");
  }else{
    img.style.display = "none";
    // để chắc chắn đóng kết nối cũ:
    img.src = "";
    hint.textContent = "Đã tắt live.";
  }
});

$("#btnSnap").addEventListener("click", async ()=>{
  st.textContent = "Đang chụp...";
  try{
    const r = await fetch("/snapshot");
    if(!r.ok){ st.textContent = "Không chụp được"; showToast("Không chụp được khung hình", "err"); return; }
    const b = await r.blob();
    img.src = URL.createObjectURL(b);
    img.style.display = "block";
    hint.textContent = "Ảnh tĩnh. Bấm Theo dõi để quay lại live.";
    showToast("Đã chụp 1 khung", "ok");
  }catch(e){ st.textContent = "Lỗi: " + e; showToast("Lỗi: " + e, "err"); }
});
</script>
</body></html>
"""

# ========= HELPERS =========
def logged_in(): return bool(session.get("logged_in"))

# ========= ROUTES =========
@app.route("/", methods=["GET"])
def index():
    return redirect(url_for("dashboard" if logged_in() else "login"))

@app.route("/login", methods=["GET","POST"])
def login():
    error=None
    if request.method=="POST":
        u=request.form.get("username","").strip(); p=request.form.get("password","")
        if u==DEMO_USER and p==DEMO_PASS:
            session["logged_in"]=True; session["username"]=u
            return redirect(url_for("dashboard"))
        error="Sai tài khoản hoặc mật khẩu."
    return render_template_string(LOGIN_HTML, error=error)

@app.route("/logout", methods=["POST"])
def logout():
    session.clear(); return redirect(url_for("login"))

@app.route("/dashboard", methods=["GET"])
def dashboard():
    if not logged_in(): return redirect(url_for("login"))
    return render_template_string(DASHBOARD_HTML,
                                  username=session.get("username","user"),
                                  esp=ESP_HOST, jpg=ESP_JPG)

@app.post("/api/open")
def api_open():
    if not logged_in(): return jsonify({"ok":False,"err":"not logged in"}),401
    try:
        r=requests.get(f"{ESP_HOST}/open?token={ESP_TOKEN}", timeout=4)
        return jsonify({"ok":r.ok,"status":r.status_code})
    except Exception as e:
        return jsonify({"ok":False,"err":str(e)}),500

@app.post("/api/close")
def api_close():
    if not logged_in(): return jsonify({"ok":False,"err":"not logged in"}),401
    try:
        r=requests.get(f"{ESP_HOST}/close?token={ESP_TOKEN}", timeout=4)
        return jsonify({"ok":r.ok,"status":r.status_code})
    except Exception as e:
        return jsonify({"ok":False,"err":str(e)}),500

# ---- STREAM PROXY (tạo MJPEG từ /jpg, tránh lỗi chunked) ----
@app.get("/proxy/stream")
def proxy_stream():
    if not logged_in(): return "Not authorized", 401
    boundary = "frame"
    try:
        fps = int(request.args.get("fps","8"))
    except: fps = 8
    fps = max(1, min(20, fps))
    interval = 1.0 / fps
    sess = requests.Session()

    def generate():
        import time
        while True:
            t0 = time.time()
            try:
                r = sess.get(ESP_JPG, timeout=4)
                r.raise_for_status()
                img = r.content
                header = (f"\r\n--{boundary}\r\n"
                          f"Content-Type: image/jpeg\r\n"
                          f"Content-Length: {len(img)}\r\n\r\n").encode("ascii")
                yield header + img
            except Exception as e:
                msg = f"\r\n--{boundary}\r\nContent-Type: text/plain\r\n\r\nERROR: {e}\r\n"
                yield msg.encode("utf-8")
                time.sleep(1.0)
            dt = time.time() - t0
            if dt < interval: time.sleep(interval - dt)

    return Response(generate(),
        mimetype=f"multipart/x-mixed-replace; boundary={boundary}",
        headers={
            "Cache-Control":"no-cache, no-store, must-revalidate",
            "Pragma":"no-cache",
            "Connection":"keep-alive"
        })

# ---- chụp 1 khung trực tiếp từ /jpg ----
@app.get("/snapshot")
def snapshot():
    if not logged_in(): return "Not authorized", 401
    try:
        r = requests.get(ESP_JPG, timeout=6)
        r.raise_for_status()
    except Exception as e:
        return f"Cannot get /jpg: {e}", 502
    return Response(r.content, mimetype="image/jpeg")

@app.get("/health")
def health():
    try:
        r = requests.get(f"{ESP_HOST}/status", timeout=3)
        return {"ok":r.ok, "status":r.status_code}
    except Exception as e:
        return {"ok":False, "err":str(e)}, 502

if __name__=="__main__":
    app.run(host="0.0.0.0", port=8080, debug=True, threaded=True)
