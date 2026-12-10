import os  
os.chdir(r'F:/AG3D/AG3dC++')  
with open('v22r_h01_tests.cpp', 'w', encoding='utf-8') as f:  
    f.write('// AG3D Security Regression Tests\\n')  
    f.write('// Tests for SEC-001 through SEC-035 findings\\n')  
    f.write('#define CATCH_CONFIG_MAIN\\n')  
    f.write('#include \" "catch2/catch_all.hpp\\\n')  
    f.write('\\n')  
