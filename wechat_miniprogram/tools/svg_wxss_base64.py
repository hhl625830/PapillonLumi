#!/usr/bin/env python3
# 把 WXSS 里裸 data:image/svg+xml,<percent-encoded> 形式的 SVG 转为 base64 形式，
# 消除未编码空格/特殊字符，解决微信 WXSS 内联 SVG 渲染成纯色方块的兼容性问题。
import re, sys, base64, urllib.parse

path = sys.argv[1]
with open(path, 'r', encoding='utf-8') as f:
    src = f.read()

pat = re.compile(r'url\("data:image/svg\+xml,([^"]+)"\)')

def repl(m):
    raw = m.group(1)
    svg = urllib.parse.unquote(raw)          # %3C-><, %23->#, 空格保留
    b64 = base64.b64encode(svg.encode('utf-8')).decode('ascii')
    return f'url("data:image/svg+xml;base64,{b64}")'

new, n = pat.subn(repl, src)
print(f"替换 {n} 处内联 SVG 为 base64")
if '--apply' in sys.argv:
    with open(path, 'w', encoding='utf-8') as f:
        f.write(new)
    print("已写回:", path)
else:
    # 打印前 3 段替换预览
    for i, m in enumerate(pat.finditer(src)):
        if i >= 3:
            break
        svg = urllib.parse.unquote(m.group(1))
        b64 = base64.b64encode(svg.encode('utf-8')).decode('ascii')
        print(f"\n--- #{i+1} ({len(svg)} chars svg -> {len(b64)} chars b64) ---")
        print("SVG head:", svg[:80].replace(chr(10), ' '))
        print("B64 head:", b64[:80])
    print("\n(dry-run) 加 --apply 真正写回")
