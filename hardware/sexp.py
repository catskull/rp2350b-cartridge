import sys, re

TOK = re.compile(r'\s*(?:(\()|(\))|("(?:[^"\\]|\\.)*")|([^\s()"]+))')


def parse(s):
    i, stack = 0, [[]]
    while True:
        m = TOK.match(s, i)
        if not m:
            if s[i:].strip():
                raise SystemExit(f"bad token at {i}: {s[i:i+40]!r}")
            break
        i = m.end()
        if m.group(1):
            stack.append([])
        elif m.group(2):
            x = stack.pop()
            stack[-1].append(x)
        else:
            stack[-1].append(m.group(3) or m.group(4))
    assert len(stack) == 1, f"unbalanced depth {len(stack)}"
    return stack[0]


if __name__ == "__main__":
  for fn in sys.argv[1:]:
    t = parse(open(fn).read()); \
    print(fn, "forms:", len(t), "head:", t[0][0], "children:", len(t[0]))
