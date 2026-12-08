with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()
idx = data.find(b'EditorApp::EditorApp')
if idx >= 0:
    print(f'EditorApp constructor at offset {idx}')
    for i in range(idx-1, max(0, idx-200), -1):
        if data[i] == 0x7d and i > 0 and data[i-1] == 0x0a:
            print(f'Found }} at offset {i}')
            for j in range(max(0,i-50), min(len(data), i+50)):
                b = data[j]
                c = chr(b) if 32 <= b <= 126 else '.'
                marker = ' <<<' if j == i else ''
                print(f'  {j:6d}: 0x{b:02x} \'{c}\'{marker}')
            break