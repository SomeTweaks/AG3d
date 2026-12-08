with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()
non_ascii = [(i, b) for i, b in enumerate(data) if b > 127]
print(f'Non-ASCII bytes: {len(non_ascii)}')
for i, b in non_ascii[:20]:
    print(f'  Offset {i}: 0x{b:02x}')