import sys 
test_lines = [ 
    for line in test_lines: 
        f.write(line + '\\n') 
test_lines = [ 
        '#include \" "src/Core/SceneSerializer.h\' 
        '#include \" "src/Core/ProjectSerializer/ProjectSerializer.h\' 
        '#include \" "src/Assets/ModelImporter.h\' 
        '#include \" "src/World/WorldPartition.h\' 
        '#include \" "src/Core/Math/AGMath.h\' 
        '#include \" "src/Core/EngineSettings/EngineSettings.h\' 
        '#include <vector>' 
        '#include <string>' 
        '#include <cstdint>' 
        '#include <cstring>' 
        '#include <filesystem>' 
        '#include <fstream>' 
        '#include <stdexcept>' 
        '#include <iostream>' 
        'namespace {' 
        'int g_failures = 0;' 
        'void Check(bool condition, const char* message) {' 
        '    if (!condition) {' 
        '    if (!condition) {' 
        '        std::cerr << \" FAIL: "\ << message << '\\n';' 
        '        ++g_failures;' 
        '    }' 
        '}' 
        '[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {' 
