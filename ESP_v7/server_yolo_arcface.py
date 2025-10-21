
"""
PC-side server:
- Receives /arm from ESP (button press).
- Pulls MJPEG from ESP /stream, runs YOLO for face detection and ArcFace for recognition.
- If matched, call back to ESP /open.
- Disarms after a successful open (or after timeout).

Requirements (install on your PC):
  pip install ultralytics==8.2.103 opencv-python==4.10.0.84 numpy==1.26.4 flask==3.0.3 requests==2.32.3 insightface==0.7.3 onnxruntime
  # If you only want detection (no identity match), you can skip insightface and set REQUIRE_IDENTITY=False.

Edit CONFIG section below before running.
Run:
  python server_yolo_arcface.py
Then on ESP, press the button to start recognition.
"""

import os
import time
import threading
import queue
import cv2
import numpy as np
import requests
from flask import Flask, request, jsonify
from urllib.parse import urljoin

# ====== CONFIG ======
ESP_HOST = os.getenv("ESP_HOST", "http://192.168.1.50")  # <-- set to your ESP IP
ESP_TOKEN = os.getenv("ESP_TOKEN", "changeme")
STREAM_URL = os.getenv("STREAM_URL", f"{ESP_HOST}/stream")

# If you don't need identity match (only "face exists"), set this False:
REQUIRE_IDENTITY = True

# Known faces folder (images of the authorized person). PNG/JPG ok.
KNOWN_FACES_DIR = os.getenv("KNOWN_FACES_DIR", "./known_faces")
EMBEDDINGS_NPZ = os.getenv("EMBEDDINGS_NPZ", "./known_faces_embeddings.npz")

# YOLO model for face detection (detect "face" class). Provide a path if you have a face model.
YOLO_MODEL = os.getenv("YOLO_MODEL", "yolov8n.pt")  # generic model; consider a face-specific model if available
YOLO_CONF   = float(os.getenv("YOLO_CONF", "0.5"))
MATCH_THRESHOLD = float(os.getenv("MATCH_THRESHOLD", "0.6"))  # cosine similarity threshold for ArcFace

# Shared token with ESP
SHARED_TOKEN = os.getenv("SHARED_TOKEN", "changeme")

# After arming, how long we try before giving up (seconds)
ARM_WINDOW_SECS = int(os.getenv("ARM_WINDOW_SECS", "20"))

# ====================

# Lazy import ultralytics/insightface so the file loads even if not installed yet
try:
    from ultralytics import YOLO
except Exception as e:
    YOLO = None

try:
    import insightface
    from insightface.app import FaceAnalysis
except Exception:
    insightface = None
    FaceAnalysis = None

app = Flask(__name__)

state = {
    "armed": False,
    "last_arm_ts": 0,
    "busy": False,
    "last_match": None,
}

frame_q: "queue.Queue[np.ndarray]" = queue.Queue(maxsize=3)

def read_mjpeg_stream(stream_url: str, stop_evt: threading.Event):
    """
    Pull frames from ESP MJPEG stream and push small JPEG frames to the queue.
    """
    while not stop_evt.is_set():
        try:
            cap = cv2.VideoCapture(stream_url)
            if not cap.isOpened():
                time.sleep(1)
                continue
            while not stop_evt.is_set():
                ret, frame = cap.read()
                if not ret:
                    break
                # Keep queue short
                if not frame_q.empty():
                    try:
                        frame_q.get_nowait()
                    except queue.Empty:
                        pass
                frame_q.put(frame)
        except Exception:
            time.sleep(1)
        finally:
            try:
                cap.release()
            except Exception:
                pass
            time.sleep(0.2)

def cosine_similarity(a: np.ndarray, b: np.ndarray) -> float:
    a = a / (np.linalg.norm(a) + 1e-9)
    b = b / (np.linalg.norm(b) + 1e-9)
    return float(np.dot(a, b))

def load_or_build_embeddings(app_insight: "FaceAnalysis"):
    names = []
    vecs = []

    if os.path.exists(EMBEDDINGS_NPZ):
        data = np.load(EMBEDDINGS_NPZ, allow_pickle=True)
        names = list(data["names"])
        vecs = list(data["vecs"])
        return names, np.array(vecs, dtype=np.float32)

    for fn in os.listdir(KNOWN_FACES_DIR):
        if not fn.lower().endswith((".jpg", ".jpeg", ".png")):
            continue
        path = os.path.join(KNOWN_FACES_DIR, fn)
        img = cv2.imread(path)
        if img is None:
            continue
        faces = app_insight.get(img)
        if not faces:
            print(f"[WARN] No face in {fn}")
            continue
        # take the biggest
        face = max(faces, key=lambda f: (f.bbox[2]-f.bbox[0])*(f.bbox[3]-f.bbox[1]))
        emb = face.normed_embedding.astype(np.float32)
        names.append(os.path.splitext(fn)[0])
        vecs.append(emb)

    if not names:
        print("[WARN] No embeddings were built; place images into known_faces/.")
        return [], np.zeros((0,512), dtype=np.float32)

    np.savez(EMBEDDINGS_NPZ, names=np.array(names, dtype=object), vecs=np.array(vecs, dtype=np.float32))
    return names, np.array(vecs, dtype=np.float32)

def recognizer_loop(stop_evt: threading.Event):
    if YOLO is None:
        print("[ERROR] ultralytics not installed; cannot run YOLO.")
        return

    model = YOLO(YOLO_MODEL)

    app_insight = None
    known_names, known_vecs = [], np.zeros((0,512), dtype=np.float32)

    if REQUIRE_IDENTITY:
        if FaceAnalysis is None:
            print("[ERROR] insightface not installed; cannot do identity match. Set REQUIRE_IDENTITY=False to only check presence of face.")
            return
        app_insight = FaceAnalysis(name="buffalo_l")  # good default
        app_insight.prepare(ctx_id=0, det_size=(640,640))
        known_names, known_vecs = load_or_build_embeddings(app_insight)
        print(f"[INFO] Loaded {len(known_names)} known identities.")

    while not stop_evt.is_set():
        if not state["armed"]:
            time.sleep(0.05)
            continue
        if time.time() - state["last_arm_ts"] > ARM_WINDOW_SECS:
            print("[INFO] Arm window expired.")
            state["armed"] = False
            continue

        try:
            frame = frame_q.get(timeout=1.0)
        except queue.Empty:
            continue

        # Detect faces (or general objects) with YOLO
        results = model.predict(source=frame, imgsz=640, conf=YOLO_CONF, verbose=False)
        matched = False
        for r in results:
            if r.boxes is None or len(r.boxes) == 0:
                continue
            for b in r.boxes:
                # If model has class labels, try to filter to "person/face".
                # We'll just proceed and crop any box for embedding.
                x1, y1, x2, y2 = map(int, b.xyxy[0].tolist())
                x1 = max(x1, 0); y1 = max(y1, 0)
                x2 = min(x2, frame.shape[1]-1); y2 = min(y2, frame.shape[0]-1)
                if x2 <= x1 or y2 <= y1: 
                    continue
                crop = frame[y1:y2, x1:x2]

                if REQUIRE_IDENTITY:
                    faces = app_insight.get(crop)
                    if not faces:
                        continue
                    best = max(faces, key=lambda f: (f.bbox[2]-f.bbox[0])*(f.bbox[3]-f.bbox[1]))
                    probe = best.normed_embedding.astype(np.float32)

                    if known_vecs.shape[0] == 0:
                        continue
                    sims = np.dot(known_vecs / (np.linalg.norm(known_vecs, axis=1, keepdims=True)+1e-9),
                                  probe / (np.linalg.norm(probe)+1e-9))
                    idx = int(np.argmax(sims))
                    sim = float(sims[idx])
                    name = known_names[idx]
                    if sim >= MATCH_THRESHOLD:
                        print(f"[MATCH] {name} similarity={sim:.3f}")
                        matched = True
                        state["last_match"] = {"name": name, "sim": sim}
                        break
                else:
                    # Only presence of a box is enough
                    matched = True
                    state["last_match"] = {"name": "face", "sim": 1.0}
                    break

            if matched:
                try:
                    url = urljoin(ESP_HOST + "/", f"open?token={ESP_TOKEN}")
                    requests.get(url, timeout=3)
                    print("[INFO] Requested ESP to open door.")
                except Exception as e:
                    print(f"[ERR] open request failed: {e}")

                # Disarm after success
                state["armed"] = False
                break

# ================== Flask endpoints ==================
@app.get("/arm")
def arm():
    token = request.args.get("token", "")
    if token != SHARED_TOKEN:
        return jsonify({"ok": False, "err": "bad token"}), 401
    val = request.args.get("value", "1")
    if val not in ("0", "1"):
        return jsonify({"ok": False, "err": "value 0/1"}), 400
    state["armed"] = (val == "1")
    state["last_arm_ts"] = time.time() if state["armed"] else 0
    return jsonify({"ok": True, "armed": state["armed"]})

@app.get("/status")
def status():
    return jsonify({
        "ok": True,
        "armed": state["armed"],
        "last_match": state["last_match"]
    })

def main():
    stop_evt = threading.Event()

    t_reader = threading.Thread(target=read_mjpeg_stream, args=(STREAM_URL, stop_evt), daemon=True)
    t_reader.start()

    t_recog = threading.Thread(target=recognizer_loop, args=(stop_evt,), daemon=True)
    t_recog.start()

    app.run(host="0.0.0.0", port=5000)

if __name__ == "__main__":
    main()
