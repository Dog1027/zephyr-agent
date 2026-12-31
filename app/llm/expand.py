#!/usr/bin/env python3
"""Fills in the marks {rules:A|B}, {functions:A|B} and {memory:A|B} in a text for the LLM: A if the firmware has them, otherwise B.

A and B may contain more marks. Everything else stays as it is, also other braces such as {hardware}.

expand.py IN OUT [rules] [functions] [memory]
"""

import re
import sys

MARK = re.compile(r"\{(rules|functions|memory):")


def expand(text, available):
    out = ""
    while m := MARK.search(text):
        depth, middle = 0, None
        for end in range(m.end(), len(text)):
            if text[end] == "{":
                depth += 1
            elif text[end] == "|" and depth == 0 and middle is None:
                middle = end
            elif text[end] == "}":
                if depth == 0:
                    break
                depth -= 1
        else:
            raise ValueError("no } for " + text[m.start():m.start() + 60])
        if middle is None:
            raise ValueError("no | in " + text[m.start():end + 1])
        chosen = text[m.end():middle] if m[1] in available else text[middle + 1:end]
        out += text[:m.start()] + expand(chosen, available)
        text = text[end + 1:]
    return out + text


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8") as f:
        source = f.read()
    try:
        result = expand(source, sys.argv[3:])
    except ValueError as e:
        sys.exit(f"{sys.argv[1]}: {e}")
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(result)
