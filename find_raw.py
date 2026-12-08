import re
with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()
for m in re.finditer(b'R"', data):
    print(f'Raw string start at {m.start()}')
    end = data.find(b')"', m.start())
    if end >= 0:
        print(f'  End at {end}')
    else:
        print(f'  NO END FOUND!')