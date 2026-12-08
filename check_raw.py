with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()
start = data.find(b'R"(')
if start >= 0:
    end = data.find(b')"', start)
    if end >= 0:
        raw = data[start:end+2]
        print(f'Raw string: {start} to {end}, length {len(raw)}')
        idx = raw.find(b')"')
        while idx >= 0:
            if idx < len(raw) - 2:
                print(f'Premature )" at offset {idx}: {raw[max(0,idx-20):idx+20]}')
            else:
                print(f'Final )" at offset {idx}')
            idx = raw.find(b')"', idx+1)