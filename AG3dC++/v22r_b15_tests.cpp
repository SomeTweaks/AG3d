#include <iostream> 
#include <string> 
#include <vector>  
#include <fstream>  
#include <sstream>  
#include <filesystem>  
#include <cmath>  
#include <algorithm>  
#include <random>  
#include <chrono> 
  
namespace fs = std::filesystem;  
  
int g_failures = 0;  
 
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << " FAIL: \ << message << \\\n\;
        ++g_failures;
    } else {
        std::cout << " PASS: \ << message << \\\n\;
    }

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestShaderMatrixScript() {
    fs::path scriptPath = " tools/v22/shader_matrix.py\;
    Check(fs::exists(scriptPath), " shader_matrix.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << " FAIL: \ << message << \\\n\;
        ++g_failures;
    } else {
        std::cout << " PASS: \ << message << \\\n\;
    }

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

void TestShaderMatrixScript() {
    fs::path scriptPath = " tools/v22/shader_matrix.py\;
    Check(fs::exists(scriptPath), " shader_matrix.py exists\);
    std::ifstream script(scriptPath);
    std::string content((std::istreambuf_iterator<char>(script)), std::istreambuf_iterator<char>());
    Check(content.find(" VS|PS|CS\) != std::string::npos, \shader_matrix.py has stage regex\);
    Check(content.find(" vs_5_0\) != std::string::npos, \shader_matrix.py targets vs_5_0\);
    Check(content.find(" ps_5_0\) != std::string::npos, \shader_matrix.py targets ps_5_0\);
    Check(content.find(" cs_5_0\) != std::string::npos, \shader_matrix.py targets cs_5_0\);
    Check(content.find(" dxc\) != std::string::npos, \shader_matrix.py uses dxc\);
}

void TestV22VerifyScript() {
    fs::path scriptPath = " tools/v22_verify.cmd\;
