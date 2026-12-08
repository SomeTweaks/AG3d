with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()

offset = 221754
print(f"Bytes around offset {offset}:")
for i in range(max(0, offset-50), min(len(data), offset+100)):
    b = data[i]
    c = chr(b) if 32 <= b <= 126 else '.'
    marker = ' <<<' if i == offset else ''
    print(f"{i:6d}: 0x{b:02x} '{c}'{marker}")