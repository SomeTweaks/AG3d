import sys 
path = r'F:\AG3D\AG3dC++\v22r_a04_tests.cpp' 
with open(path, 'a', encoding='utf-8') as f: 
    f.write('// ============================================================') 
    f.write('// F-04: GLTF/OBJ Loader Bounds Tests') 
    f.write('// ============================================================') 
    f.write('TEST(GLTFLoader, AccessorIndex_OOB_Rejected) {') 
    f.write('    const char* gltf_json = ' + chr(34) + '{' + chr(92) + chr(92) + chr(34) + 'accessors' + chr(92) + chr(92) + chr(34) + ': [ { ' + chr(92) + chr(92) + chr(34) + 'bufferView' + chr(92) + chr(92) + chr(34) + ': 5 } ], ' + chr(92) + chr(92) + chr(34) + 'bufferViews' + chr(92) + chr(92) + chr(34) + ': [ { ' + chr(92) + chr(92) + chr(34) + 'buffer' + chr(92) + chr(92) + chr(34) + ': 0, ' + chr(92) + chr(92) + chr(34) + 'byteLength' + chr(92) + chr(92) + chr(34) + ': 100 } ], ' + chr(92) + chr(92) + chr(34) + 'buffers' + chr(92) + chr(92) + chr(34) + ': [ { ' + chr(92) + chr(92) + chr(34) + 'byteLength' + chr(92) + chr(92) + chr(34) + ': 100 } ]}' + chr(34) + ';') 
