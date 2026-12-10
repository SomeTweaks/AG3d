def write_round2():  
    with open('round2.md', 'w') as f:  
        f.write('## Round 2 Findings (AG3dC++ source tree)\\n\\n')  
        f.write('### R2-01 (HIGH) - ModelImporter.cpp: OBJ face index OOB (confirms F-05)\\n')  
        f.write('**File:** src/Assets/ModelImporter.cpp:52\\n')  
        f.write('**Issue:** mesh.indices.push_back(vi[i] - 1); with no validation of vi[i].\\n')  
        f.write('- vi[i] == 0 wraps to 0xFFFFFFFF (OBJ is 1-based).\\n')  
        f.write('- vi[i]  - index in consumer (GPU draw / vertex buffer build).\\n')  
        f.write('- Only f %d %d %d (position-only) format parsed; f v/vt/vn silently dropped (correctness).\\n')  
