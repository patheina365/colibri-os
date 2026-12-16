#!/usr/bin/env python3
"""
Pack the extension:  python3 tools/vscode-colibri/make_vsix.py  ->  output/colibri-<version>.vsix

A .vsix is a ZIP. Besides the extension itself it gets the folder "built-in": the SDK, build.py and
tools/run.py as they are in the repository right now. So the extension is complete on its own,
and nothing has to be kept twice here. After a change to the SDK: pack again (and raise "version").
"""

import json
import os
import zipfile
from pathlib import Path
from xml.sax.saxutils import escape

HERE = Path(os.path.abspath(__file__)).parent
ROOT = HERE.parent.parent
OWN = ["package.json", "extension.js", "colibri_tool.py", "snippets.json", "README.md"]

MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<PackageManifest Version="2.0.0" xmlns="http://schemas.microsoft.com/developer/vsx-schema/2011">
  <Metadata>
    <Identity Language="en-US" Id="{name}" Version="{version}" Publisher="{publisher}" />
    <DisplayName>{displayName}</DisplayName>
    <Description xml:space="preserve">{description}</Description>
    <Categories>{categories}</Categories>
    <Properties><Property Id="Microsoft.VisualStudio.Code.Engine" Value="{engine}" /></Properties>
  </Metadata>
  <Installation><InstallationTarget Id="Microsoft.VisualStudio.Code" /></Installation>
  <Dependencies />
  <Assets>
    <Asset Type="Microsoft.VisualStudio.Code.Manifest" Path="extension/package.json" Addressable="true" />
    <Asset Type="Microsoft.VisualStudio.Services.Content.Details" Path="extension/README.md" Addressable="true" />
  </Assets>
</PackageManifest>
"""
TYPES = {"json": "application/json", "js": "application/javascript", "py": "text/x-python", "md": "text/markdown",
         "c": "text/plain", "h": "text/plain", "txt": "text/plain", "png": "image/png", "vsixmanifest": "text/xml"}


def make(folder=HERE / "output"):
    info = json.loads((HERE / "package.json").read_text(encoding="utf-8"))
    files = {"extension/" + f: HERE / f for f in OWN}
    built_in = [ROOT / "build.py", ROOT / "tools" / "run.py"]
    built_in += [f for f in sorted((ROOT / "sdk").rglob("*")) if f.is_file() and not f.name.startswith(".")]
    files.update({"extension/built-in/" + f.relative_to(ROOT).as_posix(): f for f in built_in})
    unknown = {f.suffix for f in files.values()} - {"." + t for t in TYPES}
    if unknown:
        raise SystemExit("Add these file endings to TYPES: %s" % " ".join(sorted(unknown)))
    types = "".join('<Default Extension=".%s" ContentType="%s" />' % t for t in TYPES.items())
    folder.mkdir(parents=True, exist_ok=True)
    target = folder / ("%s-%s.vsix" % (info["name"], info["version"]))
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        def add(name, data):            # a fixed date: the same files always give the same package
            z.writestr(zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0)), data, zipfile.ZIP_DEFLATED)
        add("[Content_Types].xml", '<?xml version="1.0" encoding="utf-8"?>\n<Types xmlns='
            '"http://schemas.openxmlformats.org/package/2006/content-types">%s</Types>\n' % types)
        add("extension.vsixmanifest", MANIFEST.format(
            engine=escape(info["engines"]["vscode"]), categories=escape(",".join(info["categories"])),
            **{k: escape(info[k]) for k in ("name", "version", "publisher", "displayName", "description")}))
        for name, source in files.items():
            add(name, source.read_bytes())
    return target


if __name__ == "__main__":
    made = make()
    print("%s  (%d KB)" % (made, made.stat().st_size // 1024))
