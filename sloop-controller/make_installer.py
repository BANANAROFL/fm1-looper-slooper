#!/usr/bin/env python3
"""One self-contained installer page: SLOOP's own installer (web/make_site.py's output) with the
package inside it, so it installs a custom build when opened from disk.

  make_installer.py SITE_DIR OUT.html
"""
import base64
import sys
from pathlib import Path

site, out = Path(sys.argv[1]), Path(sys.argv[2])
html = (site / "webapp" / "installer" / "index.html").read_text(encoding="utf-8")
packages = list((site / "firmware").glob("*.fwsc"))
assert len(packages) == 1, packages
data = base64.b64encode(packages[0].read_bytes()).decode("ascii")
# The installer fetches its package; hand it the embedded copy. It still checks identity and SHA-256.
shim = ('<script>(function(){const data="' + data + '";const real=window.fetch;'
        'window.fetch=(url,opts)=>String(url).endsWith(".fwsc")?Promise.resolve(new Response('
        'Uint8Array.from(atob(data),c=>c.charCodeAt(0)))):real(url,opts);})();</script>')
mark = "<title>"
assert html.count(mark) >= 1
out.parent.mkdir(parents=True, exist_ok=True)
out.write_text(html.replace(mark, shim + mark, 1), encoding="utf-8")
print(f"{out}: {out.stat().st_size} B, holds {packages[0].name}")
