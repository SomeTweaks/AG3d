"""python build_all.py [--python-exe]  -> builds the C++ engine (g++/clang++/cl) and optionally a PyInstaller exe of the Python engine."""
import os, shutil, subprocess, sys
os.chdir(os.path.dirname(os.path.abspath(__file__)))
if os.path.exists("engine_settings.py"):  # regenerate C++ defaults from the Python registry
    hdr = subprocess.run([sys.executable, "engine_settings.py", "--cpp"], capture_output=True, text=True, check=True).stdout
    open("settings_fields.h", "w").write(hdr)
exe = "hybrid_engine.exe" if os.name == "nt" else "hybrid_engine"
for cc in ("g++", "clang++"):
    if shutil.which(cc):
        subprocess.run([cc, "-O3", "-std=c++17", "-pthread", "hybrid_engine.cpp", "-o", exe], check=True); break
else:
    if shutil.which("cl"): subprocess.run(["cl", "/O2", "/std:c++17", "/EHsc", "hybrid_engine.cpp", "/Fe:" + exe], check=True)
    else: sys.exit("no C++ compiler found (install g++, clang++ or MSVC)")
print("built", exe)
if "--python-exe" in sys.argv:
    subprocess.run([sys.executable, "-m", "PyInstaller", "--noconfirm", "--onefile", "--name", "HybridEnginePy",
                    "--collect-all", "moderngl", "--hidden-import", "glcontext", "game_script_bridge.py"], check=True)
    print("built dist/HybridEnginePy")
