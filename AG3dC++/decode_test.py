import base64, zlib 
with open(r'F:\AG3D\AG3dC++\test_compressed.b64', 'r') as f:  
    encoded = f.read().strip()  
compressed = base64.b64decode(encoded)  
content = zlib.decompress(compressed).decode('utf-8')  
with open(r'F:\AG3D\AG3dC++\v22r_t01_tests.cpp', 'w', encoding='utf-8') as f:  
    f.write(content)  
print('Decoded and written') 
