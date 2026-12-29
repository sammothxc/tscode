"""Line-at-a-time syntax coloring. A line's colors depend only on its text and
the state left by the line before, so both are cached together."""
import re
from functools import lru_cache

TEXT, KEYWORD, STRING, COMMENT, NUMBER, PREPROC, FUNC, TYPE = range(8)

C_WORDS = ("break case continue default do else enum extern for goto if inline register return "
           "sizeof static struct switch typedef union volatile while const auto").split()
C_TYPES = ("char double float int long short signed unsigned void size_t ssize_t bool FILE "
           "int8_t int16_t int32_t uint8_t uint16_t uint32_t").split()
PY_WORDS = ("and as assert async await break class continue def del elif else except finally for from "
            "global if import in is lambda nonlocal not or pass raise return try while with yield "
            "True False None").split()
SH_WORDS = ("if then else elif fi for in do done while until case esac function return exit export "
            "local shift set unset echo test cd source").split()

NUM = r"\b(?:0[xX][0-9a-fA-F]+|\d+(?:\.\d+)?)[uUlLfF]*\b"
WORD = r"[A-Za-z_]\w*"
STR = r'"(?:\\.|[^"\\])*(?:"|$)|\'(?:\\.|[^\'\\])*(?:\'|$)'


def _lang(rules, words, types=(), blocks=(), call=True):
    names = [f"(?P<k{i}>{rx})" for i, (rx, _) in enumerate(rules)]
    return (re.compile("|".join(names)), [k for _, k in rules], frozenset(words), frozenset(types),
            dict(blocks), call)


LANGS = {
    "c": _lang([(r"/\*", COMMENT), (r"//.*", COMMENT), (r"^\s*#\s*\w+", PREPROC), (STR, STRING),
                (NUM, NUMBER), (WORD, TEXT)], C_WORDS, C_TYPES, {"/*": "*/"}),
    "python": _lang([(r'"""|\'\'\'', STRING), (r"#.*", COMMENT), (r"^\s*@[\w.]+", PREPROC), (STR, STRING),
                     (NUM, NUMBER), (WORD, TEXT)], PY_WORDS, ("self", "int", "str", "bytes", "list", "dict"),
                    {'"""': '"""', "'''": "'''"}),
    "shell": _lang([(r"(?:^|(?<=\s))#.*", COMMENT), (STR, STRING), (r"\$\(?\{?\w+[)}]?", PREPROC),
                    (NUM, NUMBER), (WORD, TEXT)], SH_WORDS, call=False),
}
EXT = {"c": "c", "h": "c", "cpp": "c", "cc": "c", "hpp": "c", "js": "c", "java": "c", "go": "c", "s": "c",
       "py": "python", "sh": "shell", "mk": "shell", "cfg": "shell", "pkg": "shell", "config": "shell"}

LINE_COMMENT = {"c": b"//", "python": b"#", "shell": b"#"}


def language(name, first=""):
    base = name.rsplit("/", 1)[-1]
    if base.startswith("Makefile"):
        return "shell"
    if first.startswith("#!"):
        return "python" if "python" in first else "shell"
    return EXT.get(base.rsplit(".", 1)[-1].lower()) if "." in base else None


NAMES = {"cpp": "C++", "cc": "C++", "hpp": "C++", "js": "JavaScript", "java": "Java", "go": "Go",
         "s": "Assembly", "mk": "Makefile", "cfg": "Config", "pkg": "Config", "config": "Config"}


def title(name, lang):
    """what to call the language on screen; several share one set of coloring rules"""
    if lang == "diff":
        return "Changes"
    base = name.rsplit("/", 1)[-1]
    if base.startswith("Makefile"):
        return "Makefile"
    named = NAMES.get(base.rsplit(".", 1)[-1].lower()) if "." in base else None
    return named or {"c": "C", "python": "Python", "shell": "Shell"}.get(lang, "Text")


def plain(cls, n):
    """-> runs for n characters of one class"""
    return bytes(cls << 5 | min(32, n - i) - 1 for i in range(0, n, 32)) if cls else b""


@lru_cache(maxsize=60000)
def color(lang, state, text):
    """-> (runs, state for the next line); each run is a byte: class << 5 | length - 1"""
    cls = bytearray(len(text))
    if lang:
        rx, kinds, words, types, blocks, call = LANGS[lang]
        pos = 0
        while pos <= len(text):
            if state:                                   # inside a comment or string block
                end = text.find(blocks[state], pos)
                stop = len(text) if end < 0 else end + len(blocks[state])
                kind = COMMENT if state == "/*" else STRING
                cls[pos:stop] = bytes([kind]) * (stop - pos)
                if end < 0:
                    break
                pos, state = stop, ""
                continue
            m = rx.search(text, pos)
            if not m:
                break
            tok, kind = m.group(), kinds[int(m.lastgroup[1:])]
            if tok in blocks:
                state, pos = tok, m.end()
                cls[m.start():pos] = bytes([kind]) * len(tok)
                continue
            if kind == TEXT:
                if tok in words:
                    kind = KEYWORD
                elif tok in types:
                    kind = TYPE
                elif call and text[m.end():m.end() + 1] == "(":
                    kind = FUNC
            cls[m.start():m.end()] = bytes([kind]) * len(tok)
            pos = max(m.end(), pos + 1)
    runs, i = bytearray(), 0
    while i < len(cls):
        j = i
        while j < len(cls) and j - i < 32 and cls[j] == cls[i]:
            j += 1
        runs.append(cls[i] << 5 | j - i - 1)
        i = j
    if runs and not any(cls):
        runs.clear()                                    # plain text needs no runs
    return bytes(runs), state
