with open("F:/AG3D/AG3dC++/v22r_e02_tests.cpp", "r") as f:
    c = f.read()
c = c.replace(b"Chech\"whiteTexture", b"Check(whiteTexture")
with open("F:/AG3D/AG3dC++v22r_e02_tests.cpp", "w") as f:
    f.write(c)
print("Fixed")