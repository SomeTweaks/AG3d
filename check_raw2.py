with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()

# Check around each raw string
for offset in [37449, 86625, 86903, 194813]:
    print(f"\n=== Offset {offset} ===")
    context = data[max(0,offset-50):offset+100]
    print(context.decode('utf-8', errors='replace'))