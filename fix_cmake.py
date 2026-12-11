#!/usr/bin/env python3
with open(r'F:\AG3D\AG3dC++\CMakeLists.txt', 'r', encoding='utf-8') as f:
    lines = f.readlines()

# Replace lines 424-429 (1-indexed) - the v22j test comment block
# 0-indexed: 423-428
new_lines = lines[:423]  # keep up to line 423

# Add new content after line 423 (which is index 422, the empty line before v22j)
# Actually, let me just replace indices 423-428 (5 lines: 424-429 1-indexed)
# Lines 424-429 in 1-indexed = indices 423-428 in 0-indexed

# Replace from index 423 to end, but we want to replace only the 5 lines
# Let me construct the new file content

# Keep lines 1-423 (1-indexed), then add new test, then skip old lines 424-429
new_content = lines[:423]  # lines 1-423 (0-indexed 0-422)

# Add new test section
new_content.append('# v22j traffic test - deterministic lane-following traffic unit tests.\n')
new_content.append('if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/v22j_traffic_tests.cpp" AND TARGET TrafficV22)\n')
new_content.append('    add_executable(v22j_traffic_tests v22j_traffic_tests.cpp)\n')
new_content.append('    target_link_libraries(v22j_traffic_tests PRIVATE TrafficV22)\n')
new_content.append('    add_test(NAME v22j_traffic_tests COMMAND v22j_traffic_tests)\n')
new_content.append('endif()\n')

# Add remaining lines after index 428 (0-indexed), which is line 430 1-indexed
# Actually lines[429] is line 430 1-indexed which is "endif()"
# We want to keep from line 430 onwards (1-indexed) = indices 429 onwards
new_content.extend(lines[429:])  # skip old lines 424-429 (1-indexed), keep from 430

with open(r'F:\AG3D\AG3dC++\CMakeLists.txt', 'w', encoding='utf-8') as f:
    f.writelines(new_content)

print('Replaced successfully - lines', len(new_content), 'lines written')
