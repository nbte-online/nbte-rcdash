"""Check a workspace against the coding standard (sdk/docs/coding-standard.md).

    python3 -m nbte.lint [PATH...]          check PATHs (default: the whole workspace)
    python3 -m nbte.lint --baseline         write every problem found now into the baseline
    python3 -m nbte.lint --all              list known problems too, not only new ones

Checks that a machine can do: a header comment in every file, lines up to 120 characters, functions up to 60
lines, no single-letter globals or C functions, PEP 8 names in Python. Problems that existed when the standard was
adopted live in lint-baseline.txt at the workspace root; they are reported only with --all. A new problem, or more long
lines in a file than the baseline allows, makes the exit code 1. C and C++ are read line by line, not parsed: a
function is found by its definition at column 0 and its closing brace at column 0.
"""
import argparse
import ast
import os
import re
import sys

from nbte import workspace

MAX_LINE = 120
MAX_FUNCTION = 60
BASELINE_NAME = "lint-baseline.txt"
DEFAULT_ROOTS = ("apps", "sdk", "devtools", "tools", "installer", "emulator")
SKIP_DIRS = {".git", "build", "vendor", "node_modules", "__pycache__", "work", "local", "packages", "releases",
             "dist", ".venv", ".venv-gui", "third_party", "third_party-build"}
C_SUFFIXES = (".c", ".h", ".cpp", ".hpp", ".ino")
SUFFIXES = C_SUFFIXES + (".py", ".js", ".sh")
# Names that frameworks call by name: unittest, http.server, ast.NodeVisitor.
FRAMEWORK_NAMES = re.compile(r"^(setUp|tearDown)(Class|Module)?$|^do_[A-Z]+$|^visit_[A-Za-z]+$|^generic_visit$")
SNAKE = re.compile(r"^_{0,2}[a-z][a-z0-9_]*$")
PASCAL = re.compile(r"^_?[A-Z][A-Za-z0-9]*$")
C_KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "typedef", "struct", "enum", "union", "do", "else"}
C_DEFINITION = re.compile(r"^[A-Za-z_][\w\s\*&:<>,~]*?\b([A-Za-z_~][\w:~]*)\s*\(")
C_SHORT_GLOBAL = re.compile(r"^(?:static\s+)?(?:(?:const|volatile|unsigned|struct)\s+)*[A-Za-z_]\w*[\s\*]+\**"
                            r"([A-Za-z](?:_n)?)\s*(?:\[[^\]]*\])?\s*[=;]")
C_STRUCT_GLOBAL = re.compile(r"^}\s*([A-Za-z](?:_n)?)\s*(?:\[[^\]]*\])?\s*[=;]")


class Problem:
    """One finding: which file, which rule, what it is about, and how many (only long lines are counted)."""

    def __init__(self, path, rule, name="", count=1, line=0):
        self.path, self.rule, self.name, self.count, self.line = path, rule, name, count, line

    def key(self):
        """What identifies the problem across edits: line numbers move, names and rules stay."""
        return (self.path, self.rule, self.name)

    def __str__(self):
        where = "%s:%d" % (self.path, self.line) if self.line else self.path
        detail = " %s" % self.name if self.name else ""
        amount = " (%d)" % self.count if self.rule == "long-lines" else ""
        return "%s: %s%s%s" % (where, self.rule, detail, amount)


def source_files(root, paths):
    """Every checked source file under PATHS, as paths relative to ROOT, sorted."""
    found = []
    for start in paths:
        full = os.path.join(root, start)
        if os.path.isfile(full):
            found.append(os.path.relpath(full, root))
            continue
        for folder, dirs, files in os.walk(full):
            dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and not d.startswith("."))
            found += [os.path.relpath(os.path.join(folder, f), root) for f in files if f.endswith(SUFFIXES)]
    return sorted(set(found))


def has_header(path, lines):
    """True when the file opens with a comment (after a shebang), or a Python module opens with a docstring."""
    body = [line.strip() for line in lines if line.strip()]
    if body and body[0].startswith("#!"):
        body = body[1:]
    if not body:
        return True
    first = body[0]
    if path.endswith((".py", ".sh")):
        return first.startswith(("#", '"""', "'''", 'r"""'))
    return first.startswith(("//", "/*"))


def c_functions(lines):
    """(name, first line, length) of each C/C++ function defined at column 0 with its closing brace at column 0."""
    found, start, name = [], None, None
    for number, line in enumerate(lines, 1):
        if start is None:
            match = C_DEFINITION.match(line)
            one_line = "{" in line and line.count("{") == line.count("}")
            if match and not line.rstrip().endswith(";") and match.group(1) not in C_KEYWORDS:
                if one_line:
                    found.append((match.group(1), number, 1))
                else:
                    start, name = number, match.group(1)
        elif line.startswith("}"):
            found.append((name, start, number - start + 1))
            start = None
        elif line.rstrip().endswith(";") and not line.startswith((" ", "\t", "{")):
            start = None
    return found


def check_c(path, lines):
    """Long functions and single-letter globals of a C or C++ file."""
    problems = []
    for name, start, length in c_functions(lines):
        if length > MAX_FUNCTION:
            problems.append(Problem(path, "long-function", name, line=start))
        if len(name) == 1:
            problems.append(Problem(path, "short-name", name, line=start))
    for number, line in enumerate(lines, 1):
        match = C_SHORT_GLOBAL.match(line) or C_STRUCT_GLOBAL.match(line)
        if match and not line.startswith(("return", "#")):
            problems.append(Problem(path, "short-global", match.group(1), line=number))
    return problems


def check_python(path, text):
    """Long functions, single-letter module names and non-PEP 8 names of a Python file."""
    try:
        tree = ast.parse(text)
    except SyntaxError as error:
        return [Problem(path, "syntax-error", str(error.msg), line=error.lineno or 0)]
    problems = []
    for node in ast.walk(tree):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            if node.end_lineno - node.lineno + 1 > MAX_FUNCTION:
                problems.append(Problem(path, "long-function", node.name, line=node.lineno))
            if not SNAKE.match(node.name) and not FRAMEWORK_NAMES.match(node.name):
                problems.append(Problem(path, "function-name", node.name, line=node.lineno))
        elif isinstance(node, ast.ClassDef) and not PASCAL.match(node.name):
            problems.append(Problem(path, "class-name", node.name, line=node.lineno))
    for node in tree.body:
        targets = node.targets if isinstance(node, ast.Assign) else []
        for target in targets:
            if isinstance(target, ast.Name) and len(target.id.strip("_")) == 1:
                problems.append(Problem(path, "short-global", target.id, line=node.lineno))
    return problems


def check_file(root, path):
    """Every problem of one file."""
    with open(os.path.join(root, path), encoding="utf-8", errors="replace") as handle:
        text = handle.read()
    lines = text.splitlines()
    problems = [] if has_header(path, lines) else [Problem(path, "no-header", line=1)]
    long_lines = sum(1 for line in lines if len(line) > MAX_LINE)
    if long_lines:
        problems.append(Problem(path, "long-lines", count=long_lines))
    if path.endswith(C_SUFFIXES):
        problems += check_c(path, lines)
    elif path.endswith(".py"):
        problems += check_python(path, text)
    return problems


def read_baseline(path):
    """Known problems: key -> allowed count. A missing file means no known problems."""
    known = {}
    if not os.path.exists(path):
        return known
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            if line.strip() and not line.startswith("#"):
                file, rule, name, count = line.rstrip("\n").split("\t")
                known[(file, rule, name)] = int(count)
    return known


def write_baseline(path, problems):
    """Store PROBLEMS as the known ones, one tab-separated line each, sorted."""
    rows = sorted("%s\t%s\t%s\t%d" % (p.path, p.rule, p.name, p.count) for p in problems)
    with open(path, "w", encoding="utf-8") as handle:
        handle.write("# Known coding-standard problems, from nbte lint --baseline.\n")
        handle.write("# Fix them when you touch the code; never add lines by hand.\n")
        handle.writelines(row + "\n" for row in rows)


def new_problems(problems, known):
    """The problems the baseline does not cover: unknown keys, or more long lines than allowed."""
    return [p for p in problems if p.key() not in known or p.count > known[p.key()]]


def main(argv=None):
    """Check, report and return the exit code: 0 clean or only known problems, 1 new problems."""
    parser = argparse.ArgumentParser(prog="nbte lint", description="check code against the coding standard")
    parser.add_argument("paths", nargs="*", help="files or folders inside the workspace (default: all of it)")
    parser.add_argument("--baseline", action="store_true", help="write the problems found now as the known ones")
    parser.add_argument("--all", action="store_true", help="also list problems the baseline knows")
    args = parser.parse_args(argv)
    root = workspace.root()
    paths = args.paths or [d for d in DEFAULT_ROOTS if os.path.isdir(os.path.join(root, d))]
    paths = [os.path.relpath(os.path.abspath(p), root) if os.path.exists(p) else p for p in paths]
    problems = [p for path in source_files(root, paths) for p in check_file(root, path)]
    baseline = os.path.join(root, BASELINE_NAME)
    if args.baseline:
        write_baseline(baseline, problems)
        print("%d known problems written to %s" % (len(problems), BASELINE_NAME))
        return 0
    fresh = new_problems(problems, read_baseline(baseline))
    for problem in problems if args.all else fresh:
        print(problem)
    print("%d problems, %d new" % (len(problems), len(fresh)), file=sys.stderr)
    return 1 if fresh else 0


if __name__ == "__main__":
    sys.exit(main())
