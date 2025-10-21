# app.py — Web điều khiển + ArcFace (đăng ký/nhận diện)
# Chạy:
#   pip install flask requests numpy opencv-python insightface onnxruntime
#   python app.py  -> http://<IP_PC>:8080
#
# Lưu ý:
# - Dùng camera endpoint /jpg để ổn định.
# - Nhận diện chạy tối đa 3s mỗi lần bấm.

from flask import Flask, render_template_string, request, redirect, url_for, session, jsonify, Response
import threading, time, json, os, io
import numpy as np
import cv2
import requests

# ====== Cấu hình ESP ======
ESP_HOST  = "http://192.168.1.12"
ESP_TOKEN = "changeme"
ESP_JPG   = f"{ESP_HOST}/jpg"

# ====== Tài khoản demo ======
DEMO_USER = "user"
DEMO_PASS = "123456"

# ====== Nhận diện (ArcFace) ======
# - Dùng insightface (SCRFD detector + ArcFace r100)
# - Ngưỡng cosine: 0.35~0.45 (tùy môi trường). Mặc định 0.38.
ARCFACE_THRESHOLD = 0.38
REGISTER_SAMPLES  = 5            # số ảnh lấy khi đăng ký
MAX_RECOGNIZE_SEC = 3.0          # thời gian nhận diện tối đa mỗi lần bấm

# Lưu DB ở cùng thư mục
DB_PATH = "faces_db.json"
os.makedirs("faces", exist_ok=True)

# Tải model 1 lần
print("[ArcFace] initializing models...")
from insightface.app import FaceAnalysis
_faceapp = FaceAnalysis(name="buffalo_l")  # gồm: det + arcface
_faceapp.prepare(ctx_id=0, det_size=(640, 640))
print("[ArcFace] ready.")

# ====== Flask ======
app = Flask(__name__)
app.secret_key = "dev-secret-key"

# ------- TEMPLATES -------
BASE_HTML = """
<!doctype html><html lang="vi"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cửa thông minh</title>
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
  background:linear-gradient(180deg, rgba(255,255,255,.9), rgba(255,255,255,.75));
  border-bottom:1px solid #e5e7eb; padding:14px 18px; display:flex; align-items:center; justify-content:space-between;
}
.brand{display:flex; align-items:center; gap:10px}
.logo{
  width:36px; height:36px; border-radius:10px; background:conic-gradient(from 180deg, #60a5fa, #a78bfa, #60a5fa);
  box-shadow:0 8px 24px rgba(37,99,235,.3), inset 0 0 20px rgba(255,255,255,.6);
}
h1{font-size:18px; margin:0}
.badge{color:#475569; background:#eef2ff; padding:4px 8px; font-size:12px; border-radius:999px; border:1px solid #dbeafe}
.wrap{max-width:1200px; margin:24px auto; padding:0 16px}

.tabs{display:flex; gap:8px; margin-bottom:16px}
.tab{padding:10px 14px; border-radius:10px; border:1px solid #e5e7eb; background:#fff; cursor:pointer; font-weight:700; color:#334155}
.tab.active{background:linear-gradient(180deg,#fff,#f8fafc); border-color:#c7d2fe; box-shadow:0 6px 20px rgba(37,99,235,.15)}
.grid{display:grid; gap:18px}
@media (min-width: 1080px){ .grid{ grid-template-columns: 420px 1fr; } }

.card{
  background:linear-gradient(180deg, #fff, #f8fafc); border:1px solid #e5e7eb; border-radius:18px;
  box-shadow:0 18px 50px rgba(15,23,42,.08); overflow:hidden;
}
.card h2{margin:0; padding:16px 16px 0; font-size:16px}
.card .body{padding:16px}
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
.select{appearance:none; padding:10px 12px; border-radius:12px; border:1px solid #e5e7eb; background:#fff; color:#0f172a; font-weight:600}

.status{margin-top:10px; color:var(--muted); min-height:24px}
.viewer{padding:12px; background:#f1f5f9; border-top:1px solid #e5e7eb}
.stream{
  width:100%; max-width:860px; aspect-ratio: 4/3; background:#e5e7eb; border:1px solid #e2e8f0; border-radius:14px;
  box-shadow:inset 0 0 0 1px #fff, 0 12px 28px rgba(2,6,23,.08);
  display:none; object-fit:contain;
}
.small{font-size:13px; color:#64748b}
.list{display:flex; flex-wrap:wrap; gap:8px; margin-top:6px}
.tag{padding:6px 10px; border-radius:999px; border:1px solid #e5e7eb; background:#fff; font-size:12px}
.input{width:100%; max-width:300px; padding:10px 12px; border-radius:12px; border:1px solid #e5e7eb; outline:0}
.toast{
  position:fixed; right:16px; bottom:16px; min-width:220px; max-width:70vw; z-index:50;
  background:#111827; color:#f9fafb; padding:12px 14px; border-radius:12px; box-shadow:0 12px 30px rgba(0,0,0,.25);
  opacity:0; transform:translateY(10px); pointer-events:none; transition:all .25s ease;
}
.toast.show{opacity:1; transform:none; pointer-events:auto}
.toast.ok{background:#065f46} .toast.err{background:#7f1d1d} .toast.warn{background:#92400e}
</style>
</head>
<body>
<header>
  <div class="brand"><div class="logo"></div><div><h1>Cửa thông minh</h1><div class="badge">Xin chào {{username}}</div></div></div>
  <form method="post" action="/logout"><button class="btn warn" type="submit">Đăng xuất</button></form>
</header>

<div class="wrap">
  <div class="tabs">
    <div class="tab active" data-tab="control">Điều khiển</div>
    <div class="tab" data-tab="recognize">Nhận diện</div>
    <div class="tab" data-tab="register">Đăng ký người mới</div>
  </div>

  <div id="tab-control" class="grid">
    <div class="card">
      <h2>Điều khiển cửa</h2>
      <div class="body">
        <div class="toolbar">
          <button id="btnOpen" class="btn success">Mở cửa</button>
          <button id="btnClose" class="btn">Đóng cửa</button>
          <button id="btnMonitor" class="btn secondary">Theo dõi</button>
          <select id="fps" class="select">
            <option value="5">5 fps</option><option value="8" selected>8 fps</option><option value="12">12 fps</option><option value="15">15 fps</option><option value="20">20 fps</option>
          </select>
        </div>
        <div id="status" class="status">Sẵn sàng.</div>
      </div>
      <div class="viewer">
        <img id="stream" class="stream" src="" alt="Live stream">
        <div class="small">Bấm <b>Theo dõi</b> để bật live. Sử dụng trong tab Nhận diện để mở cửa tự động.</div>
      </div>
    </div>

    <div class="card">
      <h2>Danh sách người đã đăng ký</h2>
      <div class="body">
        <div id="faces" class="list"></div>
        <div class="small">Tổng: <span id="faceCount">0</span></div>
      </div>
    </div>
  </div>

  <div id="tab-recognize" class="grid" style="display:none">
    <div class="card">
      <h2>Nhận diện & mở cửa</h2>
      <div class="body">
        <div class="toolbar">
          <button id="btnStartRec" class="btn success">Bắt đầu nhận diện (3s)</button>
          <button id="btnSnap" class="btn">Chụp 1 khung</button>
        </div>
        <div id="recStatus" class="status">Chờ bắt đầu…</div>
      </div>
      <div class="viewer">
        <img id="recImg" class="stream" src="" alt="Khung ảnh">
      </div>
    </div>
  </div>

  <div id="tab-register" class="grid" style="display:none">
    <div class="card">
      <h2>Đăng ký người mới</h2>
      <div class="body">
        <div class="toolbar">
          <input id="regName" class="input" placeholder="Nhập tên người dùng (VD: VuKien)">
          <button id="btnRegister" class="btn">Bắt đầu đăng ký (lấy {{samples}} ảnh)</button>
        </div>
        <div id="regStatus" class="status">Hệ thống sẽ lấy {{samples}} ảnh liên tiếp và trích xuất embedding ArcFace.</div>
      </div>
      <div class="viewer">
        <img id="regImg" class="stream" src="" alt="Khung đăng ký">
      </div>
    </div>
  </div>
</div>

<div id="toast" class="toast">...</div>

<script>
const $ = s=>document.querySelector(s);
const tabs = document.querySelectorAll(".tab");
tabs.forEach(t => t.addEventListener("click", () => {
  tabs.forEach(x=>x.classList.remove("active")); t.classList.add("active");
  ["control","recognize","register"].forEach(id=>{
    $("#tab-"+id).style.display = (t.dataset.tab===id) ? "" : "none";
  });
}));

function toast(msg, type="ok"){
  const el = $("#toast");
  el.textContent = msg;
  el.className = "toast show " + type;
  setTimeout(()=> el.classList.remove("show"), 2200);
}

async function getFaces(){
  const r = await fetch("/api/faces"); const j = await r.json();
  const box = $("#faces"); box.innerHTML = "";
  j.items.forEach(n=>{
    const d = document.createElement("div"); d.className="tag"; d.textContent = n; box.appendChild(d);
  });
  $("#faceCount").textContent = j.items.length;
}
getFaces();

// -------- Điều khiển + xem live --------
const st=$("#status"), img=$("#stream"), fpsEl=$("#fps");
let live=false;
async function post(u){ st.textContent="Đang gửi lệnh..."; try{ const r=await fetch(u,{method:"POST"}); const j=await r.json(); st.textContent=j.ok?"Thành công.":"Thất bại"; toast(st.textContent, j.ok?"ok":"err"); }catch(e){ st.textContent="Lỗi: "+e; toast(st.textContent,"err"); } }
$("#btnOpen").addEventListener("click", ()=> post("/api/open"));
$("#btnClose").addEventListener("click", ()=> post("/api/close"));
$("#btnMonitor").addEventListener("click", ()=>{
  live=!live;
  if(live){ img.src="/proxy/stream?fps="+encodeURIComponent(fpsEl.value)+"&ts="+Date.now(); img.style.display="block"; toast("Đã bật live"); }
  else { img.style.display="none"; img.src=""; toast("Đã tắt live","warn"); }
});

// -------- Nhận diện --------
const recSt=$("#recStatus"), recImg=$("#recImg");
$("#btnStartRec").addEventListener("click", async ()=>{
  recSt.textContent = "Đang nhận diện 3s...";
  recImg.src = "/snapshot?ts="+Date.now(); recImg.style.display="block";
  try{
    const r = await fetch("/api/recognize", {method:"POST"});
    const j = await r.json();
    if(j.ok){
      recSt.textContent = "Kết quả: " + j.name + " (sim=" + j.sim.toFixed(3) + ")";
      toast("Nhận diện: " + j.name + " ✓", "ok");
    }else{
      recSt.textContent = "Không khớp người nào (" + (j.reason||"") + ")";
      toast("Không khớp", "warn");
    }
  }catch(e){
    recSt.textContent = "Lỗi: " + e; toast("Lỗi: "+e, "err");
  }
});

// -------- Đăng ký --------
const regSt=$("#regStatus"), regImg=$("#regImg");
$("#btnRegister").addEventListener("click", async ()=>{
  const name = $("#regName").value.trim();
  if(!name){ toast("Nhập tên trước đã","warn"); return; }
  regSt.textContent = "Đang lấy mẫu & trích xuất...";
  regImg.src = "/snapshot?ts="+Date.now(); regImg.style.display="block";
  const r = await fetch("/api/faces/register", {method:"POST", headers:{"Content-Type":"application/json"}, body:JSON.stringify({name})});
  const j = await r.json();
  if(j.ok){ regSt.textContent = "Đăng ký xong: " + j.name + " (mẫu=" + j.samples + ")"; toast("Đăng ký thành công","ok"); getFaces(); }
  else { regSt.textContent = "Thất bại: " + (j.err||""); toast("Đăng ký thất bại","err"); }
});

// tab mặc định
document.querySelector('.tab[data-tab="control"]').click();
</script>
</body></html>
"""

LOGIN_HTML = """
<!doctype html><html lang="vi"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Đăng nhập</title>
<style>
:root{ --bg:#eef2f7; --card:#ffffff; --ink:#0f172a; --muted:#6b7280; --brand:#2563eb; --ring:rgba(37,99,235,.3);}
*{box-sizing:border-box} html,body{height:100%}
body{
  margin:0; font-family:ui-sans-serif,system-ui,Segoe UI,Roboto,Helvetica,Arial;
  color:var(--ink); background:radial-gradient(1200px 600px at 20% -10%, #dbeafe 0, transparent 60%), radial-gradient(1000px 800px at 120% 20%, #dcfce7 0, transparent 55%), var(--bg);
  display:flex; align-items:center; justify-content:center; padding:24px;
}
.card{width:380px; background:linear-gradient(180deg, #fff, #f8fafc); border:1px solid #e5e7eb; border-radius:20px; box-shadow:0 20px 60px rgba(15,23,42,.12); padding:28px;}
h1{margin:0 0 8px; font-size:22px} p{margin:0 0 18px; color:var(--muted)}
label{display:block; font-size:13px; color:#475569; margin:12px 0 6px}
input{width:100%; padding:12px 14px; border-radius:12px; border:1px solid #e5e7eb; outline:0; background:#fff; transition: box-shadow .2s, border-color .2s}
input:focus{border-color:#93c5fd; box-shadow:0 0 0 6px var(--ring)}
button{width:100%; margin-top:14px; padding:12px 14px; border:none; border-radius:12px; cursor:pointer; color:#fff; font-weight:700; background:linear-gradient(135deg, var(--brand), #4f46e5); box-shadow:0 8px 22px rgba(37,99,235,.35)}
.error{margin-top:12px; color:#ef4444; font-size:14px}
.hint{background:#f1f5f9; border:1px dashed #d1d5db; color:#475569; font-size:12px; padding:8px 10px; border-radius:10px; margin-bottom:10px}
</style>
</head>
<body>
  <form class="card" method="post" action="/login">
    <h1>Đăng nhập</h1>
    <p>Đi vào bảng điều khiển cửa thông minh.</p>
    <div class="hint">Tài khoản <b>user</b> • Mật khẩu <b>123456</b></div>
    <label>Tài khoản</label><input name="username" placeholder="user" required autofocus />
    <label>Mật khẩu</label><input name="password" type="password" placeholder="123456" required />
    <button type="submit">Vào hệ thống</button>
    {% if error %}<div class="error">{{error}}</div>{% endif %}
  </form>
</body></html>
"""

# ------- DB helpers -------
def load_db():
    if not os.path.exists(DB_PATH):
        return {}
    with open(DB_PATH, "r", encoding="utf-8") as f:
        return json.load(f)

def save_db(db):
    with open(DB_PATH, "w", encoding="utf-8") as f:
        json.dump(db, f, ensure_ascii=False, indent=2)

def l2_norm(v):
    n = np.linalg.norm(v)
    return v if n == 0 else (v / n)

def cosine(a, b):
    return float(np.dot(a, b))

# ------- Face ops -------
def grab_jpg_bytes(timeout=4):
    r = requests.get(ESP_JPG, timeout=timeout)
    r.raise_for_status()
    return r.content

def extract_embedding(bgr):
    # detect faces
    faces = _faceapp.get(bgr)
    if not faces:
        return None, None
    # lấy mặt lớn nhất
    faces.sort(key=lambda f: (f.bbox[2]-f.bbox[0])*(f.bbox[3]-f.bbox[1]), reverse=True)
    f = faces[0]
    emb = f.normed_embedding  # đã L2-norm sẵn (insightface)
    bbox = [int(x) for x in f.bbox]
    return emb, bbox

def register_person(name):
    name = name.strip()
    if not name:
        return False, "empty-name"
    db = load_db()
    vecs = []
    for i in range(REGISTER_SAMPLES):
        img_bytes = grab_jpg_bytes()
        arr = np.frombuffer(img_bytes, dtype=np.uint8)
        bgr = cv2.imdecode(arr, cv2.IMREAD_COLOR)
        emb, box = extract_embedding(bgr)
        if emb is None:
            return False, f"no-face-on-sample-{i+1}"
        vecs.append(np.asarray(emb, dtype=np.float32))
        time.sleep(0.15)
    mean = l2_norm(np.mean(np.stack(vecs, axis=0), axis=0))
    db[name] = {"embedding": mean.tolist()}
    save_db(db)
    return True, {"name": name, "samples": len(vecs)}

def recognize_once(deadline_ts):
    """loop lấy ảnh cho tới khi hết thời gian hoặc khớp"""
    db = load_db()
    if not db:
        return False, "no-db"
    # convert db to numpy
    names = list(db.keys())
    mat = np.stack([np.array(db[n]["embedding"], dtype=np.float32) for n in names], axis=0)

    best_name = None
    best_sim = -1.0
    while time.time() < deadline_ts:
        try:
            img_bytes = grab_jpg_bytes(timeout=3)
            arr = np.frombuffer(img_bytes, dtype=np.uint8)
            bgr = cv2.imdecode(arr, cv2.IMREAD_COLOR)
            emb, box = extract_embedding(bgr)
            if emb is None:
                continue
            q = np.asarray(emb, dtype=np.float32)  # đã được L2-norm
            sims = (mat @ q)  # cosine vì đều đã norm
            idx = int(np.argmax(sims))
            sim = float(sims[idx])
            if sim > best_sim:
                best_sim = sim
                best_name = names[idx]
            if sim >= ARCFACE_THRESHOLD:
                return True, {"name": names[idx], "sim": sim}
        except Exception as e:
            # bỏ qua khung lỗi và tiếp tục
            time.sleep(0.05)
            continue
    if best_name is not None:
        return False, {"name": best_name, "sim": best_sim}
    return False, "timeout"

# ====== Auth helpers ======
def logged_in(): return bool(session.get("logged_in"))

# ====== ROUTES ======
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
    return render_template_string(BASE_HTML, username=session.get("username","user"), samples=REGISTER_SAMPLES)

# ---- Điều khiển cửa ----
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

# ---- Live (proxy tái mã hóa từ /jpg) ----
@app.get("/proxy/stream")
def proxy_stream():
    if not logged_in(): return "Not authorized", 401
    boundary = "frame"
    try: fps = int(request.args.get("fps","8"))
    except: fps = 8
    fps = max(1, min(20, fps))
    interval = 1.0 / fps
    sess = requests.Session()

    def generate():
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
        headers={"Cache-Control":"no-cache, no-store, must-revalidate","Pragma":"no-cache","Connection":"keep-alive"})

# ---- Snapshot 1 frame ----
@app.get("/snapshot")
def snapshot():
    if not logged_in(): return "Not authorized", 401
    try:
        img = grab_jpg_bytes(timeout=6)
        return Response(img, mimetype="image/jpeg")
    except Exception as e:
        return f"Cannot get /jpg: {e}", 502

# ---- Face DB APIs ----
@app.get("/api/faces")
def api_faces():
    if not logged_in(): return jsonify({"ok":False}),401
    db = load_db()
    return jsonify({"ok":True, "items": sorted(db.keys())})

@app.post("/api/faces/register")
def api_register():
    if not logged_in(): return jsonify({"ok":False, "err":"not logged in"}),401
    name = (request.json or {}).get("name","").strip()
    try:
        ok, info = register_person(name)
        if ok:
            return jsonify({"ok":True, **info})
        else:
            return jsonify({"ok":False, "err":info}), 400
    except Exception as e:
        return jsonify({"ok":False, "err":str(e)}), 500

@app.post("/api/recognize")
def api_recognize():
    if not logged_in(): return jsonify({"ok":False, "err":"not logged in"}),401
    deadline = time.time() + MAX_RECOGNIZE_SEC
    ok, info = recognize_once(deadline)
    if ok:
        # mở cửa khi khớp
        try:
            requests.get(f"{ESP_HOST}/open?token={ESP_TOKEN}", timeout=3)
        except: pass
        return jsonify({"ok":True, "name":info["name"], "sim": float(info["sim"])})
    else:
        if isinstance(info, dict):
            return jsonify({"ok":False, "name":info.get("name"), "sim": float(info.get("sim",-1.0)), "reason":"no-match"})
        return jsonify({"ok":False, "reason": info})

@app.get("/health")
def health():
    try:
        r = requests.get(f"{ESP_HOST}/status", timeout=3)
        return {"ok":r.ok, "status":r.status_code}
    except Exception as e:
        return {"ok":False, "err":str(e)}, 502

if __name__=="__main__":
    app.run(host="0.0.0.0", port=8080, debug=True, threaded=True)
