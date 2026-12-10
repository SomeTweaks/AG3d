import base64  
data=open('full_test.b64').read()  
open('v22r_i01_tests.cpp','wb').write(base64.b64decode(data))  
print('Decoded') 
