"""Checks a web app folder: files, nbtapp.ini and JavaScript the engine on the head unit cannot run.

  from nbte.web import check
  for problem in check.check_folder("Tachometer"):
      print(problem)
  for hint in check.hints_folder("Tachometer"):
      print("hint:", hint)

The engine is WebKit of 2016: ES2015 works except modules and Proxy, newer syntax stops the whole file. That is a
problem; a missing function or a CSS property is a hint, because the app may bring its own replacement. The check
reads the text with comments, strings and regular expressions taken out; it is not a full parser, so the emulator
has the last word.
"""
import os
import re

NAME = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]{0,30}$")
FILE_NAME = re.compile(r"^[A-Za-z0-9_-][A-Za-z0-9._-]{0,62}$")
TYPES = {".html": "text/html; charset=utf-8", ".js": "application/javascript; charset=utf-8",
         ".css": "text/css; charset=utf-8", ".json": "application/json; charset=utf-8", ".svg": "image/svg+xml",
         ".png": "image/png", ".jpg": "image/jpeg", ".gif": "image/gif", ".ttf": "font/ttf", ".woff": "font/woff"}
PACKAGE_FILES = ("nbtapp.ini", "version.txt")
MOST_BYTES = 4 * 1024 * 1024
INI_BYTES = 2048                       # the head unit reads no more of nbtapp.ini

_WORD = r"(?<![\w$.])"
SYNTAX = (
    (re.compile(_WORD + r"import\s*[\w{*(]|" + _WORD + r"import\s*['\"]"), "import: build one plain script"),
    (re.compile(_WORD + r"export\s+(default|const|let|var|function|class|\{|\*)|" + _WORD + r"export\s*\{"),
     "export: build one plain script"),
    (re.compile(_WORD + r"Proxy\s*\("), "Proxy (Vue 3 needs it; Vue 2 and Preact do not)"),
    (re.compile(_WORD + r"async\s+(function|\(|\w+\s*=>)|" + _WORD + r"async\s*\("), "async functions"),
    (re.compile(_WORD + r"await\s+[\w$(\[]"), "await"),
    (re.compile(r"\?\.(?!\d)"), "the ?. operator"),
    (re.compile(r"\?\?"), "the ?? operator"),
    (re.compile(r"\*\*"), "the ** operator"),
    (re.compile(r"[{,]\s*\.\.\.[\w$]+[^{}()\[\]]*\}"), "... inside an object"),
    (re.compile(_WORD + r"catch\s*\{"), "catch without (error)"),
    (re.compile(r",\s*\)"), "comma before the closing bracket"),
    (re.compile(r"(?<![\w$])\d+_\d"), "_ inside numbers"),
)
MISSING = (
    (re.compile(_WORD + r"fetch\s*\("), "fetch: use XMLHttpRequest"),
    (re.compile(_WORD + r"URLSearchParams\b"), "URLSearchParams"),
    (re.compile(_WORD + r"IntersectionObserver\b"), "IntersectionObserver"),
    (re.compile(_WORD + r"ResizeObserver\b"), "ResizeObserver"),
    (re.compile(_WORD + r"Object\.(entries|values|fromEntries)\b"), "Object.entries and its kin: use Object.keys"),
    (re.compile(r"\.pad(Start|End)\s*\("), "padStart and padEnd"),
    (re.compile(r"querySelectorAll\s*\([^()]*\)\s*\.forEach\b"), "forEach on a NodeList: use Array.from(list)"),
)
STYLES = (
    (re.compile(r"display\s*:\s*(inline-)?grid\b"), "grid: use flex"),
    (re.compile(r"(?<![\w-])gap\s*:"), "gap: use margins"),
    (re.compile(r"position\s*:\s*sticky\b"), "position: sticky"),
    (re.compile(r"(?<![\w-])clamp\s*\("), "clamp()"),
    (re.compile(r"(?<![\w-])inset\s*:"), "inset: use top, right, bottom, left"),
)
_CSS_COMMENT = re.compile(r"/\*.*?\*/", re.DOTALL)
_STYLE = re.compile(r"<style\b[^>]*>(.*?)</style>", re.IGNORECASE | re.DOTALL)
_PLAIN = re.compile(r"""//[^\n]*|/\*.*?\*/|'(?:\\.|[^'\\\n])*'|"(?:\\.|[^"\\\n])*"|"""
                    r"""(?P<lead>[=(,:;!&|?{}\[]\s*)/(?![/*])(?:\\.|\[(?:\\.|[^\]\\\n])*\]|[^/\\\n\[])+/[a-z]*""",
                    re.DOTALL)
_SCRIPT = re.compile(r"<script\b([^>]*)>(.*?)</script>", re.IGNORECASE | re.DOTALL)
_FROM_NET = re.compile(r"""<(?:script|link|img)\b[^>]*?(?:src|href)\s*=\s*["']?((?:https?:)?//[^"'\s>]+)""",
                       re.IGNORECASE)


def app_name(folder):
    """The app's name on the head unit: the name of its folder."""
    return os.path.basename(os.path.abspath(folder))


def read_ini(folder):
    """nbtapp.ini of FOLDER as a dictionary, {} when it is not there."""
    values = {}
    try:
        with open(os.path.join(folder, "nbtapp.ini"), encoding="utf-8") as f:
            for line in f:
                key, equals, value = line.partition("=")
                if equals and not key.startswith("#"):
                    values.setdefault(key.strip(), value.strip())
    except FileNotFoundError:
        pass
    return values


def without_strings(source):
    """JavaScript with comments, strings and regular expressions blanked, line numbers kept."""
    def blank(match):
        """Keep the text before the match and its line breaks."""
        text = match.group(0)
        lead = match.group("lead") or ""
        quotes = "''" if text[0] in "'\"" else ""
        return lead + quotes + "\n" * text[len(lead):].count("\n")
    return _PLAIN.sub(blank, source)


def check_script(source, name="script", first_line=1):
    """Problems of one script as "name:line: text"."""
    plain = without_strings(source)
    found = []
    for pattern, text in SYNTAX:
        match = pattern.search(plain)
        if match:
            line = first_line + plain.count("\n", 0, match.start())
            found.append("%s:%d: the head unit's engine has no %s" % (name, line, text)
                         if not text.startswith(("import", "export"))
                         else "%s:%d: the head unit's engine does not run %s" % (name, line, text))
    return found


def _missing(patterns, source, name, first_line):
    found = []
    for pattern, text in patterns:
        match = pattern.search(source)
        if match:
            line = first_line + source.count("\n", 0, match.start())
            found.append("%s:%d: the head unit's engine lacks %s" % (name, line, text))
    return found


def hints_file(source, name):
    """Functions and CSS the engine lacks, in one .js, .css or .html file, as "name:line: text"."""
    ending = os.path.splitext(name)[1]
    if ending == ".js":
        return _missing(MISSING, without_strings(source), name, 1)
    if ending == ".css":
        return _missing(STYLES, _CSS_COMMENT.sub(lambda m: "\n" * m.group(0).count("\n"), source), name, 1)
    found = []
    for part, patterns, group in ((_SCRIPT, MISSING, 2), (_STYLE, STYLES, 1)):
        for match in part.finditer(source):
            text = match.group(group)
            text = without_strings(text) if patterns is MISSING else text
            found += _missing(patterns, text, name, source.count("\n", 0, match.start(group)) + 1)
    return found


def hints_folder(folder):
    """hints_file for every script, style and page of the web app in FOLDER."""
    found = []
    for name in package_files(folder):
        if os.path.splitext(name)[1] in (".js", ".css", ".html"):
            with open(os.path.join(folder, name), encoding="utf-8", errors="replace") as f:
                found += hints_file(f.read(), name)
    return found


def check_page(source, name):
    """Problems of one HTML page: scripts inside it, modules, files taken from the internet."""
    found = []
    for match in _SCRIPT.finditer(source):
        line = source.count("\n", 0, match.start(2)) + 1
        if re.search(r"""type\s*=\s*["']?module""", match.group(1), re.IGNORECASE):
            found.append("%s:%d: type=\"module\" scripts are skipped by the head unit's engine" % (name, line))
        found += check_script(match.group(2), name, line)
    for match in _FROM_NET.finditer(source):
        line = source.count("\n", 0, match.start()) + 1
        found.append("%s:%d: %s comes from the internet; put the file into the app" % (name, line, match.group(1)))
    return found


def _check_ini(folder):
    values = read_ini(folder)
    if not values:
        return ["nbtapp.ini is missing or empty"]
    found = ["nbtapp.ini: no %s=" % key for key in ("title", "web") if not values.get(key)]
    page = values.get("web", "")
    if page and (os.path.splitext(page)[1] != ".html" or not os.path.isfile(os.path.join(folder, page))):
        found.append("nbtapp.ini: web=%s is not a page of this folder" % page)
    if "browser" not in [item.strip() for item in values.get("requires", "").split(",")]:
        found.append("nbtapp.ini: requires=browser is missing (the Browser app shows the pages)")
    if values.get("apps_list") != "yes":
        found.append("nbtapp.ini: apps_list=yes is missing (without it Apps does not list the app)")
    with open(os.path.join(folder, "nbtapp.ini"), "rb") as f:
        if len(f.read()) > INI_BYTES:
            found.append("nbtapp.ini is over 2 KB; the head unit reads only the first 2 KB")
    return found


def package_files(folder):
    """The names of the files that go to the head unit, sorted. Hidden files and folders are left out."""
    return sorted(name for name in os.listdir(folder)
                  if not name.startswith(".") and os.path.isfile(os.path.join(folder, name))
                  and (name in PACKAGE_FILES or os.path.splitext(name)[1] in TYPES))


def check_folder(folder):
    """Every problem of the web app in FOLDER as a list of lines; an empty list means it can be packed."""
    if not os.path.isdir(folder):
        return ["%s is not a folder" % folder]
    found = [] if NAME.match(app_name(folder)) else ["the folder name is the app's name: letters, digits, _ and - only"]
    found += _check_ini(folder)
    if not os.path.isfile(os.path.join(folder, "version.txt")):
        found.append("version.txt is missing")
    total = 0
    for name in sorted(os.listdir(folder)):
        path = os.path.join(folder, name)
        if name.startswith("."):
            continue
        if os.path.isdir(path):
            found.append("%s/: a package has no subfolders; put the files beside index.html" % name)
            continue
        total += os.path.getsize(path)
        ending = os.path.splitext(name)[1]
        if name not in PACKAGE_FILES and (ending not in TYPES or not FILE_NAME.match(name)):
            found.append("%s: the head unit does not serve this file (types: %s)" % (name, " ".join(sorted(TYPES))))
        elif ending in (".js", ".html"):
            with open(path, encoding="utf-8", errors="replace") as f:
                source = f.read()
            found += check_script(source, name) if ending == ".js" else check_page(source, name)
    if total > MOST_BYTES:
        found.append("%.1f MB in all; the head unit has little room, keep it under 4 MB" % (total / 1048576))
    return found
