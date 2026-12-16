#!/usr/bin/env python3
"""A small download page for the home network: the office apps as .colibri
packages (PowerBird, PageBird, CountBird), to fetch with Colibri's browser.

    python3 tools/webseite.py          (after build.py) writes webseite/
    python3 -m http.server 8080 --bind 0.0.0.0 --directory webseite

The packages are links to the newest build (output/USB-Stick/COLIBRI/DESKTOP),
so a new build.py is on the page right away."""
import html
import json
import os
import shutil

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SITE = os.path.join(HERE, "webseite")
BUILT = os.path.join(HERE, "output", "USB-Stick", "COLIBRI", "DESKTOP")
APPS = [("powerbird", "#e5542c", "Presentations"), ("pagebird", "#2b6fd6", "Documents"),
        ("countbird", "#1f9d55", "Spreadsheets")]

PAGE = """<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>OfficeBird - Downloads</title>
<style>
body {{ margin: 0; font-family: -apple-system, Inter, sans-serif; background: #f2f3f7; color: #1d1d22; }}
.top {{ background: linear-gradient(135deg, #5b3fd1, #c2407a); color: white; padding: 40px 48px 36px 48px; }}
.top h1 {{ margin: 0 0 6px 0; font-size: 34px; }}
.top p {{ margin: 0; font-size: 16px; color: #f4ecff; }}
.list {{ padding: 28px 48px; }}
.card {{ display: flex; align-items: center; background: white; border-radius: 16px; padding: 18px 22px;
        margin-bottom: 16px; border: 1px solid #e2e3ea; }}
.card img {{ width: 72px; height: 72px; margin-right: 22px; border-radius: 16px; }}
.text {{ flex-grow: 1; }}
.text h2 {{ margin: 0 0 2px 0; font-size: 22px; }}
.kind {{ font-size: 13px; font-weight: bold; margin-bottom: 6px; }}
.text p {{ margin: 0; font-size: 14px; color: #55565f; }}
.info {{ font-size: 12px; color: #8a8b94; margin-top: 6px; }}
.get {{ display: inline-block; color: white; text-decoration: none; font-weight: bold; font-size: 15px;
       padding: 10px 22px; border-radius: 20px; margin-left: 20px; white-space: nowrap; flex-shrink: 0; }}
.foot {{ padding: 0 48px 30px 48px; font-size: 13px; color: #6d6e78; }}
</style></head>
<body>
<div class="top"><h1>OfficeBird</h1>
<p>The office apps for Colibri OS. Click Download, then open the file from Downloads to install it.</p></div>
<div class="list">
{cards}
</div>
<div class="foot">Plain links: <a href="powerbird.colibri">PowerBird</a> · <a href="pagebird.colibri">PageBird</a> · <a href="countbird.colibri">CountBird</a><br>For programmers: <a href="Colibri-SDK.zip">Colibri-SDK.zip</a> (the guide, a template app, the SDK files)<br>Downloads go to /downloads. Double-click the .colibri file there and the Installer does the rest.</div>
</body></html>
"""

CARD = """<div class="card"><img src="{icon}" alt="">
<div class="text"><h2>{name}</h2><div class="kind" style="color: {color}">{kind}</div><p>{desc}</p>
<div class="info">Version {version} &middot; {size} KB &middot; {author}</div></div>
<a class="get" style="background: {color}" href="{file}">Download</a></div>"""


def main():
    os.makedirs(SITE, exist_ok=True)
    cards = []
    for app, color, kind in APPS:
        package = os.path.join(BUILT, app.upper() + ".COLIBRI")
        if not os.path.exists(package):
            print("  (not built yet: %s)" % app)
            continue
        info = json.load(open(os.path.join(HERE, "apps", app, "package.json")))
        link = os.path.join(SITE, app + ".colibri")
        if os.path.lexists(link):
            os.remove(link)
        os.symlink(package, link)
        shutil.copy(os.path.join(HERE, "apps", app, "icon.png"), os.path.join(SITE, app + ".png"))
        cards.append(CARD.format(icon=app + ".png", name=html.escape(info["name"]), color=color, kind=kind,
                                 desc=html.escape(info.get("description", "")), version=html.escape(info.get("version", "")),
                                 author=html.escape(info.get("author", "")), size=os.path.getsize(package) // 1024,
                                 file=app + ".colibri"))
    sdk = os.path.join(HERE, "Colibri-SDK.zip")                 # the programming package, always the newest
    link = os.path.join(SITE, "Colibri-SDK.zip")
    if os.path.lexists(link):
        os.remove(link)
    if os.path.exists(sdk):
        os.symlink(sdk, link)
    with open(os.path.join(SITE, "index.html"), "w") as f:
        f.write(PAGE.format(cards="\n".join(cards)))
    print("  Website    webseite/ (%d apps)" % len(cards))


if __name__ == "__main__":
    main()
