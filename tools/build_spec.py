"""Inline Obel Mono into design/spec.src.html -> design/spec.html (artifacts can't load fonts from other hosts)."""
import base64, pathlib
root = pathlib.Path(__file__).resolve().parent.parent / "design"
font = base64.b64encode((root / "fonts" / "ObelMono-VF.woff2").read_bytes()).decode()
src = (root / "spec.src.html").read_text(encoding="utf-8")
assert "__OBEL__" in src
(root / "spec.html").write_text(src.replace("__OBEL__", font), encoding="utf-8")
print("wrote", root / "spec.html", len(src) + len(font), "bytes")
