with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()

offset = 194813
print(f"=== Offset {offset} ===")
context = data[max(0,offset-100):offset+200]
print(context.decode('utf-8', errors='replace'))