@echo off  
chcp 65001 >nul  
set " "OUT=F:\AG3D\AG3dC++\docs\REVIEW_v22_b14.md  
(  
echo # REVIEW_v22_b14 - Assets/Importers Security Audit (Round 1) > %%OUT%%  
echo. >> %%OUT%%  
echo **Scope:** src/Assets/ModelImporter.cpp, src/Assets/ModelImporter.h, textureManager.h (root), src/Core/SceneSerializer.cpp package encode/decode functions. >> %%OUT%%  
echo **Auditor:** AG3D audit agent (read-only; this document is the only file written). >> %%OUT%%  
echo **Date:** 2026-12-09 >> %%OUT%%  
echo. >> %%OUT%%  
echo --- >> %%OUT%%  
echo. >> %%OUT%%  
echo ## Executive Summary >> %%OUT%%  
echo. >> %%OUT%%  
echo | Area | Files | Critical | High | Medium | Low | >> %%OUT%%  
echo |------|-------|----------|------|--------|-----| >> %%OUT%%  
echo | OBJ Import | ModelImporter.cpp ParseOBJ | 1 | 2 | 1 | 2 | >> %%OUT%%  
echo | GLB/glTF Import | ModelImporter.cpp LoadGLB / tiny_gltf | 1 | 2 | 2 | 1 | >> %%OUT%%  
echo | AGMAT Sidecar | ModelImporter.cpp LoadAGMAT | 0 | 1 | 1 | 1 | >> %%OUT%%  
echo | Texture Manager | textureManager.h | 1 | 1 | 2 | 1 | >> %%OUT%%  
echo | Package Encode/Decode | SceneSerializer.cpp | 0 | 1 | 2 | 2 | >> %%OUT%%  
echo. >> %%OUT%%  
echo **Total findings:** 19 (3 Critical, 7 High, 8 Medium, 7 Low) >> %%OUT%%  
echo. >> %%OUT%%  
echo --- >> %%OUT%%  
) 
