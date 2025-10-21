# app.py — Control + ArcFace + Admin + SMTP Gmail (hard-coded) + nicer UI
# pip install flask requests numpy opencv-python insightface onnxruntime bcrypt

from flask import Flask, render_template_string, request, redirect, url_for, session, jsonify, Response
import os, time, json, smtplib
from email.mime.text import MIMEText
from email.utils import formataddr
import numpy as np
import cv2
import requests
import bcrypt

# ===== ESP config =====
ESP_HOST  = "http://192.168.1.12"
ESP_TOKEN = "changeme"
ESP_JPG   = f"{ESP_HOST}/jpg"

# ===== SMTP Gmail (hard-coded) =====
GMAIL_EMAIL    = "vuquang01dl@gmail.com"
GMAIL_APP_PASS = "kjbm hhek bjsq jlej"
ALERT_TO       = "vuquang01dl@gmail.com"
FROM_NAME      = "SECURITY"
SMTP_HOST      = "smtp.gmail.com"
SMTP_PORT      = 587

# ===== ArcFace =====
ARCFACE_THRESHOLD = 0.38
REGISTER_SAMPLES  = 5
MAX_RECOGNIZE_SEC = 3.0
DB_PATH    = "faces_db.json"
USERS_PATH = "users.json"
os.makedirs("faces", exist_ok=True)

from insightface.app import FaceAnalysis
print("[ArcFace] init ...")
_faceapp = FaceAnalysis(name="buffalo_l")
_faceapp.prepare(ctx_id=0, det_size=(640,640))
print("[ArcFace] ready.")

app = Flask(__name__)
app.secret_key = "dev-secret-key"

# ===== users (bcrypt) =====
def load_users():
    if not os.path.exists(USERS_PATH):
        default = {
            "admin": {"password": bcrypt.hashpw(b"admin", bcrypt.gensalt()).decode(), "role":"admin", "active": True},
            "user":  {"password": bcrypt.hashpw(b"123456", bcrypt.gensalt()).decode(), "role":"user",  "active": True},
        }
        save_users(default); return default
    with open(USERS_PATH,"r",encoding="utf-8") as f: return json.load(f)

def save_users(u):
    with open(USERS_PATH,"w",encoding="utf-8") as f: json.dump(u,f,ensure_ascii=False,indent=2)

def verify_user(u,p):
    db=load_users()
    if u not in db or not db[u].get("active",True): return False, None
    try:
        ok=bcrypt.checkpw(p.encode(), db[u]["password"].encode())
    except: ok=False
    return (ok, db[u]["role"]) if ok else (False,None)

# ===== faces DB =====
def load_db():
    if not os.path.exists(DB_PATH): return {}
    with open(DB_PATH,"r",encoding="utf-8") as f: return json.load(f)

def save_db(db):
    with open(DB_PATH,"w",encoding="utf-8") as f: json.dump(db,f,ensure_ascii=False,indent=2)

def l2_norm(v):
    n=np.linalg.norm(v); return v if n==0 else (v/n)

def grab_jpg_bytes(timeout=4):
    r=requests.get(ESP_JPG, timeout=timeout); r.raise_for_status(); return r.content

def extract_embedding(bgr):
    faces=_faceapp.get(bgr)
    if not faces: return None, None
    faces.sort(key=lambda f:(f.bbox[2]-f.bbox[0])*(f.bbox[3]-f.bbox[1]), reverse=True)
    f=faces[0]
    return np.asarray(f.normed_embedding,dtype=np.float32), [int(x) for x in f.bbox]

def register_person(name):
    name=name.strip()
    if not name: return False, "empty-name"
    db=load_db(); vecs=[]
    for i in range(REGISTER_SAMPLES):
        arr=np.frombuffer(grab_jpg_bytes(),dtype=np.uint8)
        bgr=cv2.imdecode(arr,cv2.IMREAD_COLOR)
        emb,_=extract_embedding(bgr)
        if emb is None: return False, f"no-face-sample-{i+1}"
        vecs.append(emb); time.sleep(0.15)
    mean=l2_norm(np.mean(np.stack(vecs,0),0))
    db[name]={"embedding":mean.tolist()}
    save_db(db); return True, {"name":name,"samples":len(vecs)}

def recognize_once(deadline_ts):
    db=load_db()
    if not db: return False, "no-db"
    names=list(db.keys())
    mat=np.stack([np.array(db[n]["embedding"],dtype=np.float32) for n in names],0)
    best=(-1.0,None)
    while time.time()<deadline_ts:
        try:
            arr=np.frombuffer(grab_jpg_bytes(timeout=3),dtype=np.uint8)
            bgr=cv2.imdecode(arr,cv2.IMREAD_COLOR)
            emb,_=extract_embedding(bgr)
            if emb is None: continue
            sims=mat @ emb
            idx=int(np.argmax(sims)); sim=float(sims[idx])
            if sim>best[0]: best=(sim,names[idx])
            if sim>=ARCFACE_THRESHOLD:
                try: requests.get(f"{ESP_HOST}/open?token={ESP_TOKEN}",timeout=3)
                except: pass
                return True, {"name":names[idx],"sim":sim}
        except: time.sleep(0.05)
    if best[1] is not None: return False, {"name":best[1],"sim":best[0]}
    return False, "timeout"

# ===== email =====
def send_alert_email(subject, body):
    try:
        msg = MIMEText(body, "plain", "utf-8")
        msg["Subject"]=subject
        msg["From"]=formataddr((FROM_NAME, GMAIL_EMAIL))
        msg["To"]=ALERT_TO
        with smtplib.SMTP(SMTP_HOST, SMTP_PORT, timeout=12) as s:
            s.starttls()
            s.login(GMAIL_EMAIL, GMAIL_APP_PASS)
            s.sendmail(GMAIL_EMAIL, [ALERT_TO], msg.as_string())
        return True,"sent"
    except Exception as e:
        return False,str(e)

# ===== TEMPLATES (UI nâng cấp) =====
LOGIN_HTML = """
<!doctype html><html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Đăng nhập</title>
<style>
:root{--bg:#0b1220;--card:rgba(255,255,255,.08);--ink:#e5ecff;--muted:#8ea0c6;--brand:#6ea8fe;--ring:rgba(110,168,254,.35);}
*{box-sizing:border-box} html,body{height:100%} body{
  margin:0; display:flex; align-items:center; justify-content:center; background:
  radial-gradient(1000px 600px at -10% -10%, #1b2a5b 0, transparent 50%),
  radial-gradient(1200px 800px at 110% 10%, #143a3b 0, transparent 55%),
  linear-gradient(180deg,#0b1220,#0b1220); font-family:Inter,ui-sans-serif,system-ui}
.card{width:380px; background:var(--card); backdrop-filter: blur(18px) saturate(140%);
 border:1px solid rgba(255,255,255,.12); border-radius:20px; padding:26px;
 box-shadow:0 30px 120px rgba(0,0,0,.6), inset 0 0 0 1px rgba(255,255,255,.05); color:var(--ink)}
h1{margin:0 0 10px; font-size:22px} .hint{color:var(--muted); font-size:12px; margin-bottom:12px}
label{display:block; color:#c8d5ff; font-size:13px; margin:12px 0 6px}
input{width:100%; padding:12px 14px; border-radius:12px; border:1px solid rgba(255,255,255,.15);
 background:rgba(255,255,255,.06); color:var(--ink); outline:0; transition:box-shadow .2s,border-color .2s}
input:focus{border-color:#7aa2ff; box-shadow:0 0 0 6px var(--ring)}
button{width:100%; margin-top:14px; padding:12px 14px; border:none; border-radius:12px; cursor:pointer; color:#0b1220;
 background:linear-gradient(135deg,#9bd6ff,#6ea8fe); font-weight:800; box-shadow:0 12px 40px rgba(110,168,254,.35)}
.error{margin-top:10px; color:#fca5a5}
</style></head>
<body><form class="card" method="post" action="/">
<h1>Đăng nhập</h1>
<div class="hint">user/123456 hoặc admin/admin</div>
<label>Tài khoản</label><input name="username" required autofocus />
<label>Mật khẩu</label><input type="password" name="password" required />
<button type="submit">Vào hệ thống</button>
{% if error %}<div class="error">{{error}}</div>{% endif %}
</form></body></html>
"""

DASH_HTML = """
<!doctype html><html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Cửa thông minh</title>
<style>
:root{--bg:#0b1220;--panel:rgba(255,255,255,.06);--ink:#e5ecff;--muted:#8ea0c6;--card:#0f182c;--brand:#7aa2ff;--ok:#34d399;--warn:#f59e0b;}
*{box-sizing:border-box} html,body{height:100%} body{margin:0; background:
 radial-gradient(1400px 900px at -20% -20%, #1b2a5b 0, transparent 55%),
 radial-gradient(1200px 800px at 120% 10%, #143a3b 0, transparent 50%),
 linear-gradient(180deg,#0b1220,#0b1220); font-family:Inter,ui-sans-serif,system-ui; color:var(--ink)}
header{position:sticky;top:0;z-index:10;background:rgba(15,24,44,.65);backdrop-filter:blur(10px) saturate(140%); border-bottom:1px solid rgba(255,255,255,.1);
 display:flex;justify-content:space-between;align-items:center;padding:12px 16px}
.nav a{color:#cfe0ff;text-decoration:none;margin-right:12px} .nav a:hover{color:#fff}
.wrap{max-width:1200px;margin:20px auto;padding:0 16px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(320px,1fr));gap:16px}
.card{background:var(--panel);border:1px solid rgba(255,255,255,.12);border-radius:18px;overflow:hidden;
 box-shadow:0 24px 80px rgba(0,0,0,.35), inset 0 0 0 1px rgba(255,255,255,.05)}
.card h2{margin:0;padding:14px 14px 0}
.card .body{padding:14px}
.viewer{padding:12px;background:rgba(255,255,255,.04);border-top:1px solid rgba(255,255,255,.08)}
.btn{padding:10px 12px;border:none;border-radius:12px;color:#0b1220;background:linear-gradient(135deg,#9bd6ff,#6ea8fe);font-weight:800;cursor:pointer}
.btn.alt{background:linear-gradient(135deg,#8cf3c3,#34d399)}
.btn.warn{background:linear-gradient(135deg,#f8d092,#f59e0b)}
.select,input{padding:10px 12px;border-radius:12px;border:1px solid rgba(255,255,255,.15);background:rgba(255,255,255,.06);color:var(--ink)}
.stream{width:100%;max-width:860px;aspect-ratio:4/3;background:#0f172a;border:1px solid rgba(255,255,255,.12);border-radius:12px;display:none;object-fit:contain}
.small{font-size:12px;color:var(--muted)}
.list{display:flex;flex-wrap:wrap;gap:6px}.tag{padding:6px 10px;border-radius:999px;border:1px solid rgba(255,255,255,.12);background:rgba(255,255,255,.04)}
.status{color:var(--muted);min-height:22px}
.toast{position:fixed;right:16px;bottom:16px;min-width:220px;max-width:70vw;background:#0b1220;border:1px solid rgba(255,255,255,.18);border-radius:12px;padding:12px;color:#e5ecff;box-shadow:0 18px 60px rgba(0,0,0,.5);opacity:0;transform:translateY(10px);transition:all .25s}
.toast.show{opacity:1;transform:none}
.tabs{display:flex;gap:8px;margin-bottom:12px}
.tab{padding:10px 14px;border-radius:12px;border:1px solid rgba(255,255,255,.12);background:rgba(255,255,255,.06);cursor:pointer}
.tab.active{background:linear-gradient(180deg,rgba(255,255,255,.12),rgba(255,255,255,.06))}
</style></head>
<body>
<header><div class="nav"><a href="/dashboard">Dashboard</a> | <a href="/admin">Admin</a></div>
<form method="post" action="/logout"><button class="btn warn" type="submit">Đăng xuất</button></form></header>
<div class="wrap">

<div class="tabs">
  <div class="tab active" data-tab="ctrl">Điều khiển</div>
  <div class="tab" data-tab="rec">Nhận diện</div>
  <div class="tab" data-tab="reg">Đăng ký</div>
</div>

<div id="tab-ctrl" class="grid">
  <div class="card">
    <h2>Điều khiển</h2>
    <div class="body">
      <div style="display:flex;gap:8px;flex-wrap:wrap">
        <button id="btnOpen" class="btn alt">Mở cửa</button>
        <button id="btnClose" class="btn">Đóng cửa</button>
        <button id="btnMonitor" class="btn">Theo dõi</button>
        <select id="fps" class="select"><option>5</option><option selected>8</option><option>12</option><option>15</option><option>20</option></select>
      </div>
      <div id="status" class="status">Sẵn sàng.</div>
    </div>
    <div class="viewer">
      <img id="stream" class="stream" src="" alt="Live">
      <div class="small">Bấm <b>Theo dõi</b> để bật/tắt live.</div>
    </div>
  </div>

  <div class="card">
    <h2>Danh sách người</h2>
    <div class="body">
      <div id="faces" class="list"></div>
      <div class="small">Tổng: <span id="faceCount">0</span></div>
    </div>
  </div>
</div>

<div id="tab-rec" class="grid" style="display:none">
  <div class="card">
    <h2>Nhận diện</h2>
    <div class="body">
      <div style="display:flex;gap:8px;flex-wrap:wrap">
        <button id="btnStartRec" class="btn alt">Bắt đầu nhận diện (3s)</button>
        <button id="btnSnap" class="btn">Chụp 1 khung</button>
      </div>
      <div id="recStatus" class="status">Chờ bắt đầu…</div>
    </div>
    <div class="viewer"><img id="recImg" class="stream" src="" alt="Rec"></div>
  </div>
</div>

<div id="tab-reg" class="grid" style="display:none">
  <div class="card">
    <h2>Đăng ký người mới</h2>
    <div class="body">
      <div style="display:flex;gap:8px;flex-wrap:wrap">
        <input id="regName" placeholder="Tên người" />
        <button id="btnRegister" class="btn">Đăng ký ({{samples}} ảnh)</button>
      </div>
      <div id="regStatus" class="status">Sẽ lấy {{samples}} ảnh liên tiếp.</div>
    </div>
    <div class="viewer"><img id="regImg" class="stream" src="" alt="Reg"></div>
  </div>
</div>

</div>
<div id="toast" class="toast">...</div>
<script>
const $=s=>document.querySelector(s);
const tabs=document.querySelectorAll(".tab");
tabs.forEach(t=>t.addEventListener("click",()=>{
  tabs.forEach(x=>x.classList.remove("active")); t.classList.add("active");
  ["ctrl","rec","reg"].forEach(id=>$("#tab-"+id).style.display = (t.dataset.tab===id)?"":"none");
}));

function toast(msg){ const el=$("#toast"); el.textContent=msg; el.classList.add("show");
  setTimeout(()=>el.classList.remove("show"),2000); }

const st=$("#status"), img=$("#stream"), fps=$("#fps");
async function post(u){ st.textContent="Đang gửi..."; try{ const r=await fetch(u,{method:"POST"}); const j=await r.json(); st.textContent = j.ok?"OK":"Fail"; toast(st.textContent); }catch(e){ st.textContent="Lỗi: "+e; toast(st.textContent); } }
$("#btnOpen").addEventListener("click",()=>post("/api/open"));
$("#btnClose").addEventListener("click",()=>post("/api/close"));
$("#btnMonitor").addEventListener("click",()=>{ if(img.style.display===""||img.style.display==="none"){ img.src="/proxy/stream?fps="+fps.value+"&ts="+Date.now(); img.style.display="block"; toast("Live ON"); } else { img.style.display="none"; img.src=""; toast("Live OFF"); } });

const recSt=$("#recStatus"), recImg=$("#recImg");
$("#btnStartRec").addEventListener("click", async ()=>{ recSt.textContent="Đang nhận diện 3s..."; recImg.src="/snapshot?ts="+Date.now(); recImg.style.display="block";
  const r=await fetch("/api/recognize",{method:"POST"}); const j=await r.json();
  recSt.textContent = j.ok?("OK: "+j.name+" ("+j.sim.toFixed(3)+")"):"Không khớp"; toast(recSt.textContent); });
$("#btnSnap").addEventListener("click", async ()=>{ const r=await fetch("/snapshot"); if(r.ok){ const b=await r.blob(); recImg.src=URL.createObjectURL(b); recImg.style.display="block"; }});

const regSt=$("#regStatus"), regImg=$("#regImg");
$("#btnRegister").addEventListener("click", async ()=>{ const name=$("#regName").value.trim(); if(!name){ toast("Nhập tên"); return;}
  regSt.textContent="Đang đăng ký..."; regImg.src="/snapshot?ts="+Date.now(); regImg.style.display="block";
  const r=await fetch("/api/faces/register",{method:"POST",headers:{'Content-Type':'application/json'}, body:JSON.stringify({name})});
  const j=await r.json(); regSt.textContent=j.ok?("Đăng ký xong: "+j.name):("Thất bại: "+(j.err||"")); toast(regSt.textContent); getFaces(); });

async function getFaces(){ const r=await fetch("/api/faces"); const j=await r.json(); const box=$("#faces"); box.innerHTML=""; j.items.forEach(n=>{ const d=document.createElement("div"); d.className="tag"; d.textContent=n; box.appendChild(d);}); $("#faceCount").textContent=j.items.length; }
getFaces();
</script>
</body></html>
"""

ADMIN_HTML = """
<!doctype html><html lang="vi"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>Admin</title>
<style>
:root{--ink:#e5ecff;--muted:#9ab0da}
body{margin:0;background:#0b1220;color:var(--ink);font-family:Inter,ui-sans-serif,system-ui}
header{position:sticky;top:0;background:rgba(15,24,44,.65);backdrop-filter:blur(10px);border-bottom:1px solid rgba(255,255,255,.1);
 display:flex;justify-content:space-between;align-items:center;padding:12px 16px}
.nav a{color:#cfe0ff;text-decoration:none;margin-right:12px}
.wrap{max-width:900px;margin:20px auto;padding:0 16px}
table{width:100%;border-collapse:collapse;background:rgba(255,255,255,.06);border:1px solid rgba(255,255,255,.12);border-radius:12px;overflow:hidden}
th,td{padding:10px 12px;border-bottom:1px solid rgba(255,255,255,.08);text-align:left}
th{color:#cfe0ff;background:rgba(255,255,255,.06)}
.btn{padding:8px 12px;border:none;border-radius:10px;cursor:pointer;color:#0b1220;background:linear-gradient(135deg,#9bd6ff,#6ea8fe)}
.badge{padding:4px 8px;border-radius:999px;border:1px solid rgba(255,255,255,.15)}
.on{background:#0e3d2b;color:#a8f3c9;border-color:#1b5c44}
.off{background:#3d0e0e;color:#f7b0b0;border-color:#7a2a2a}
</style></head>
<body>
<header><div class="nav"><a href="/dashboard">Dashboard</a> | <a href="/admin">Admin</a></div>
<form method="post" action="/logout"><button class="btn" type="submit">Đăng xuất</button></form></header>
<div class="wrap">
<h2>Quản lý tài khoản</h2>
<table><tr><th>User</th><th>Role</th><th>Trạng thái</th><th>Hành động</th></tr>
{% for uname, info in users.items() %}
<tr>
  <td>{{uname}}</td>
  <td>{{info.role}}</td>
  <td>{% if info.active %}<span class="badge on">active</span>{% else %}<span class="badge off">inactive</span>{% endif %}</td>
  <td>{% if uname!="admin" %}<form method="post" action="/admin/toggle"><input type="hidden" name="user" value="{{uname}}"/><button class="btn" type="submit">Toggle</button></form>{% endif %}</td>
</tr>
{% endfor %}
</table>
</div></body></html>
"""

def logged_in(): return bool(session.get("logged_in"))

@app.route("/", methods=["GET","POST"])
def login():
    if request.method=="POST":
        u=request.form.get("username","").strip()
        p=request.form.get("password","")
        ok,role=verify_user(u,p)
        if ok:
            session["logged_in"]=True; session["username"]=u; session["role"]=role
            return redirect(url_for("dashboard"))
        return render_template_string(LOGIN_HTML, error="Sai tài khoản hoặc inactive")
    if logged_in(): return redirect(url_for("dashboard"))
    return render_template_string(LOGIN_HTML, error=None)

@app.post("/logout")
def logout():
    session.clear(); return redirect(url_for("login"))

@app.get("/dashboard")
def dashboard():
    if not logged_in(): return redirect(url_for("login"))
    return render_template_string(DASH_HTML, samples=REGISTER_SAMPLES)

# Admin
@app.get("/admin")
def admin_index():
    if not logged_in() or session.get("role")!="admin": return redirect(url_for("login"))
    users=load_users()
    class O(dict): __getattr__=dict.get
    users_view={k:O(v) for k,v in users.items()}
    return render_template_string(ADMIN_HTML, users=users_view)

@app.post("/admin/toggle")
def admin_toggle():
    if not logged_in() or session.get("role")!="admin": return redirect(url_for("login"))
    uname=request.form.get("user","")
    users=load_users()
    if uname in users and uname!="admin":
        users[uname]["active"]=not users[uname].get("active",True)
        save_users(users)
    return redirect(url_for("admin_index"))

# Điều khiển cửa & video
@app.post("/api/open")
def api_open():
    if not logged_in(): return jsonify({"ok":False}),401
    try:
        r=requests.get(f"{ESP_HOST}/open?token={ESP_TOKEN}", timeout=4)
        return jsonify({"ok":r.ok,"status":r.status_code})
    except Exception as e: return jsonify({"ok":False,"err":str(e)}),500

@app.post("/api/close")
def api_close():
    if not logged_in(): return jsonify({"ok":False}),401
    try:
        r=requests.get(f"{ESP_HOST}/close?token={ESP_TOKEN}", timeout=4)
        return jsonify({"ok":r.ok,"status":r.status_code})
    except Exception as e: return jsonify({"ok":False,"err":str(e)}),500

@app.get("/proxy/stream")
def proxy_stream():
    if not logged_in(): return "Not authorized", 401
    boundary="frame"
    try: fps=int(request.args.get("fps","8"))
    except: fps=8
    fps=max(1,min(20,fps)); interval=1.0/fps
    sess=requests.Session()
    def gen():
        while True:
            t0=time.time()
            try:
                r=sess.get(ESP_JPG, timeout=4); r.raise_for_status()
                img=r.content
                header=(f"\r\n--{boundary}\r\nContent-Type: image/jpeg\r\nContent-Length: {len(img)}\r\n\r\n").encode()
                yield header+img
            except Exception as e:
                yield (f"\r\n--{boundary}\r\nContent-Type: text/plain\r\n\r\nERROR: {e}\r\n").encode()
                time.sleep(1.0)
            dt=time.time()-t0
            if dt<interval: time.sleep(interval-dt)
    return Response(gen(), mimetype=f"multipart/x-mixed-replace; boundary={boundary}")

@app.get("/snapshot")
def snapshot():
    if not logged_in(): return "Not authorized", 401
    try:
        img=grab_jpg_bytes(timeout=6)
        return Response(img, mimetype="image/jpeg")
    except Exception as e: return f"Cannot get /jpg: {e}", 502

# Faces APIs
@app.get("/api/faces")
def api_faces():
    if not logged_in(): return jsonify({"ok":False}),401
    return jsonify({"ok":True,"items":sorted(load_db().keys())})

@app.post("/api/faces/register")
def api_register():
    if not logged_in(): return jsonify({"ok":False}),401
    name=(request.json or {}).get("name","").strip()
    try:
        ok,info=register_person(name)
        return (jsonify({"ok":True,**info}) if ok else (jsonify({"ok":False,"err":info}),400))
    except Exception as e: return jsonify({"ok":False,"err":str(e)}),500

@app.post("/api/recognize")
def api_recognize():
    if not logged_in(): return jsonify({"ok":False}),401
    ok,info=recognize_once(time.time()+MAX_RECOGNIZE_SEC)
    if ok: return jsonify({"ok":True,"name":info["name"],"sim":float(info["sim"])})
    if isinstance(info,dict): return jsonify({"ok":False,"name":info.get("name"),"sim":float(info.get("sim",-1)),"reason":"no-match"})
    return jsonify({"ok":False,"reason":info})

# ESP-facing
@app.get("/api/recognize_from_esp")
def api_recognize_from_esp():
    if request.args.get("token") != ESP_TOKEN:
        return jsonify({"ok":False,"err":"token"}),401
    ok,info=recognize_once(time.time()+MAX_RECOGNIZE_SEC)
    if ok: return jsonify({"ok":True,"name":info["name"],"sim":float(info["sim"])})
    if isinstance(info,dict): return jsonify({"ok":False,"name":info.get("name"),"sim":float(info.get("sim",-1)),"reason":"no-match"})
    return jsonify({"ok":False,"reason":info})

@app.post("/api/alert_email")
def api_alert_email():
    data=request.get_json(force=True,silent=True) or {}
    if data.get("token")!=ESP_TOKEN:
        return jsonify({"ok":False,"err":"token"}),401
    reason=data.get("reason","")
    subject="Door Alert: Face mismatch"
    body=f"ESP32-CAM báo sai khuôn mặt.\nReason: {reason}\nTime: {time.strftime('%Y-%m-%d %H:%M:%S')}"
    ok,msg=send_alert_email(subject, body)
    return jsonify({"ok":ok,"msg":msg})

@app.get("/health")
def health():
    try:
        r=requests.get(f"{ESP_HOST}/status", timeout=3)
        return {"ok":r.ok,"status":r.status_code}
    except Exception as e: return {"ok":False,"err":str(e)},502

if __name__=="__main__":
    app.run(host="0.0.0.0", port=8080, debug=True, threaded=True)
