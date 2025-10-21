
"""
Quick helper to build ArcFace embeddings for all images in ./known_faces/ into known_faces_embeddings.npz
Run:
  python enroll_faces.py
"""
import os
import cv2
import numpy as np

try:
    from insightface.app import FaceAnalysis
except Exception as e:
    raise SystemExit("Please: pip install insightface onnxruntime\n" + str(e))

KNOWN_FACES_DIR = "./known_faces"
EMBEDDINGS_NPZ = "./known_faces_embeddings.npz"

def main():
    app = FaceAnalysis(name="buffalo_l")
    app.prepare(ctx_id=0, det_size=(640,640))

    names, vecs = [], []
    for fn in os.listdir(KNOWN_FACES_DIR):
        if not fn.lower().endswith((".jpg",".jpeg",".png")):
            continue
        path = os.path.join(KNOWN_FACES_DIR, fn)
        img = cv2.imread(path)
        if img is None:
            print(f"[skip] cannot read {fn}")
            continue
        faces = app.get(img)
        if not faces:
            print(f"[warn] no face in {fn}")
            continue
        face = max(faces, key=lambda f: (f.bbox[2]-f.bbox[0])*(f.bbox[3]-f.bbox[1]))
        emb = face.normed_embedding.astype(np.float32)
        names.append(os.path.splitext(fn)[0])
        vecs.append(emb)

    if not names:
        print("No faces found. Put images into ./known_faces.")
        return

    np.savez(EMBEDDINGS_NPZ, names=np.array(names, dtype=object), vecs=np.array(vecs, dtype=np.float32))
    print(f"Saved {len(names)} embeddings to {EMBEDDINGS_NPZ}")

if __name__ == "__main__":
    main()
