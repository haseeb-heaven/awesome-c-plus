"""Original Python implementation that the C+ port is diff-tested against.

slugify(text) -> lowercase ASCII alphanumerics joined by single hyphens.
Any run of other characters becomes one hyphen; leading/trailing hyphens are
dropped; an empty or punctuation-only input returns "".
"""


def slugify(text: str) -> str:
    out = []
    prev_dash = False
    for ch in text.lower():
        if ("a" <= ch <= "z") or ("0" <= ch <= "9"):
            out.append(ch)
            prev_dash = False
        elif out and not prev_dash:
            out.append("-")
            prev_dash = True
    while out and out[-1] == "-":
        out.pop()
    return "".join(out)
