with open('F:/AG3D/AG3dC++/src/Editor/EditorApp.cpp', 'rb') as f:
    data = f.read()

# Find the end of the first raw string
start = data.find(b'R"(')
end = data.find(b')";', start)
print(f"Raw string: {start} to {end}")
print(f"Length: {end - start + 2}")

# Check the end
end_context = data[end-20:end+20]
print("End context:")
for i, b in enumerate(end_context):
    c = chr(b) if 32 <= b <= 126 else '.'
    print(f"  {end-20+i:6d}: 0x{b:02x} '{c}'")