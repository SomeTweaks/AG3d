cmake_minimum_required(VERSION 3.20)
project(hybrid_engine CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Where the editor executable is written. Each shipped version gets its own
# folder so an older build is never overwritten:
#   cmake -B build -S AG3dC++ -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v1_name
if(NOT AG3D_OUTPUT_DIR)
    set(AG3D_OUTPUT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
endif()
file(MAKE_DIRECTORY "${AG3D_OUTPUT_DIR}")
message(STATUS "Editor output directory: ${AG3D_OUTPUT_DIR}")

include(CTest)
find_package(Threads REQUIRED)

# Vendor includes
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor/tinygltf
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor/nlohmann
)

# Physics libraries.
add_library(PhysicsVehicles SHARED
    src/Physics/Vehicles/VehicleHandling.cpp
    src/Physics/Vehicles/Suspension.cpp
    src/Physics/Vehicles/VehicleDamage.cpp
)
target_include_directories(PhysicsVehicles PUBLIC
    src/Physics/Vehicles
    src/Core/Math
)

add_library(PhysicsWater SHARED
    src/Physics/Water/WaterQuads.cpp
    src/Physics/Water/WaterHeight.cpp
    src/Physics/Water/Buoyancy.cpp
)
target_include_directories(PhysicsWater PUBLIC
    src/Physics/Water
    src/Core/Math
)

# Gameplay libraries. These contain deterministic simulation logic only: no UI,
# renderer, platform or legacy-engine dependencies.
add_library(GameplayWeapons STATIC
    src/Gameplay/Weapons/Weapon.cpp
    src/Gameplay/Weapons/Projectile.cpp
    src/Gameplay/Weapons/Explosion.cpp
)
target_include_directories(GameplayWeapons PUBLIC src)

add_library(AICore STATIC
    src/AI/Core/TaskFSM.cpp
    src/AI/Core/Perception.cpp
    src/AI/Population/PopulationSpawner.cpp
    src/AI/Population/RoadNetwork.cpp
)
target_include_directories(AICore PUBLIC src)

# Camera systems: deterministic follow/orbit/free-cam behaviours plus collision
# and trauma shake. No renderer or platform headers are included here.
add_library(CameraSystem STATIC
    src/Camera/GameplayCamera.cpp
    src/Camera/CameraEffects.cpp
)
target_include_directories(CameraSystem PUBLIC src)

# Player locomotion and ragdoll physics: fixed-step capsule controller plus
# deterministic position-based active ragdoll with IK. Renderer-free.
add_library(PlayerSystem STATIC
    src/Gameplay/Player/PlayerController.cpp
)
target_include_directories(PlayerSystem PUBLIC src)

add_library(RagdollSystem STATIC
    src/Physics/Ragdoll/ActiveRagdoll.cpp
)
target_include_directories(RagdollSystem PUBLIC src)

# Grid-based island base building with socket snapping, structural stability,
# and binary persistence for server-authoritative bases.
add_library(BaseBuilding STATIC
    src/Gameplay/Building/BaseBuilding.cpp
)
target_include_directories(BaseBuilding PUBLIC src)

# Environment/atmosphere: deterministic time-of-day, sky/fog keyframes and
# weather presets. No renderer or platform headers are included here.
add_library(AtmosphereSystem STATIC
    src/Environment/Atmosphere/TimeCycle.cpp
    src/Environment/Atmosphere/WeatherSystem.cpp
)
target_include_directories(AtmosphereSystem PUBLIC src)

# World streaming: deterministic spatial indexing plus distance/LOD streaming
# for buildings, interiors, props and dynamic entities. No UI or renderer calls.
add_library(WorldStreaming STATIC
    src/World/Streaming/SpatialOctree.cpp
    src/World/Streaming/WorldStreamer.cpp
)
target_include_directories(WorldStreaming PUBLIC src)

# Assets library: 3D model import (OBJ/glTF), per-part materials, sidecar .agmat presets.
add_library(Assets STATIC
    src/Assets/ModelImporter.cpp
    src/Assets/ModelImporter.h
    vendor/tinygltf/tiny_gltf.cpp
    vendor/tinygltf/tiny_gltf.h
)
target_include_directories(Assets PUBLIC src/Core/Math src vendor/tinygltf vendor/nlohmann)

# Prop destruction: configurable two-stage breaking (bend/crack then fragment).
add_library(PropDestruction STATIC
    src/Physics/PropDestruction/PropDestruction.cpp
    src/Physics/PropDestruction/PropDestruction.h
)
target_include_directories(PropDestruction PUBLIC src/Core/Math)

# Audio engine: minimal miniaudio wrapper supporting .wav/.mp3/.ogg playback,
# 8-direction acoustic raycast, and a Tools -> Sounds editor browser.
add_library(Audio STATIC
    src/Audio/SoundManager.cpp
    src/Audio/SoundManager.h
)
target_include_directories(Audio PUBLIC src/Core/Math)

# Terrain system: chunked world-partition terrain with LOD, brushes, and spline road flattening.
add_library(TerrainSystem STATIC
    src/World/Terrain/TerrainSystem.cpp
    src/World/Terrain/TerrainSystem.h
    src/World/Terrain/LandscapeWorldPartition.h
)
target_include_directories(TerrainSystem PUBLIC src)

# Renderer-independent procedural city roads, parcels, and terrain grading.
add_library(CityRoadGridGenerator STATIC
    src/PCG/CityRoadGridGenerator.cpp
    src/PCG/CityRoadGridGenerator.h
)
target_include_directories(CityRoadGridGenerator PUBLIC src)

# Procedural city buildings: LOD meshes, interior mapping material slots and
# structural destruction. Renderer-independent (pure C++20).
add_library(BuildingGenerator STATIC
    src/PCG/BuildingGenerator.cpp
    src/PCG/BuildingGenerator.h
)
target_include_directories(BuildingGenerator PUBLIC src)

# Deterministic procedural grass placement and tree mesh generation.
add_library(ProceduralFoliage STATIC
    src/World/Foliage/ProceduralFoliageSystem.cpp
    src/World/Foliage/ProceduralFoliageSystem.h
    src/World/Foliage/ProceduralTreeGenerator.cpp
    src/World/Foliage/ProceduralTreeGenerator.h
)
target_include_directories(ProceduralFoliage PUBLIC src)

# ReHuman: parametric digital-human rig, mesh, groom, materials, procedural
# locomotion, secondary physics and LOD budgeting. Renderer-free.
add_library(ReHuman STATIC
    src/Characters/ReHuman/ReHumanTypes.cpp
    src/Characters/ReHuman/ReHumanSkeleton.cpp
    src/Characters/ReHuman/ReHumanMesh.cpp
    src/Characters/ReHuman/ReHumanGroom.cpp
    src/Characters/ReHuman/ReHumanMaterials.cpp
    src/Characters/ReHuman/ReHumanAnimator.cpp
    src/Characters/ReHuman/ReHumanPhysics.cpp
    src/Characters/ReHuman/ReHumanLod.cpp
    src/Characters/ReHuman/ReHumanSerializer.cpp
    src/Characters/ReHuman/ReHumanCharacter.cpp
)
target_include_directories(ReHuman PUBLIC src)
target_link_libraries(ReHuman PUBLIC Assets)

# Interactive world map: live map icons, interior presets, and persistence.
add_library(InteractiveWorldMap STATIC
    src/World/Map/InteractiveWorldMap.cpp
    src/World/Map/InteractiveWorldMap.h
)
target_include_directories(InteractiveWorldMap PUBLIC src)

# Renderer: DirectX 12 device, swap chain, debug line batcher, and PSO helpers.
add_library(Renderer STATIC
    src/Renderer/Renderer.cpp
)
target_include_directories(Renderer PUBLIC src)

add_executable(hybrid_engine hybrid_engine.cpp)
target_link_libraries(hybrid_engine PRIVATE
    Threads::Threads
    GameplayWeapons
    AICore
    CameraSystem
    PlayerSystem
    RagdollSystem
    AtmosphereSystem
    WorldStreaming
    BaseBuilding
    Assets
    TerrainSystem
    PropDestruction
    Audio
    InteractiveWorldMap
    EngineSystem
    RockstarCamera
    ProjectSerializer
)

add_library(EngineSystem STATIC
    src/Core/EngineSettings/EngineSettings.h
    src/Core/EngineSettings/EngineSettings.cpp
)
target_include_directories(EngineSystem PUBLIC src/Core/Math src/Core/EngineSettings)

add_library(RockstarCamera STATIC
    src/Core/RockstarCamera/RockstarCamera.cpp
    src/Core/RockstarCamera/RockstarCamera.h
)
target_include_directories(RockstarCamera PUBLIC src/Core/Math)

add_library(ProjectSerializer STATIC
    src/Core/ProjectSerializer/ProjectSerializer.cpp
    src/Core/ProjectSerializer/ProjectSerializer.h
)
target_include_directories(ProjectSerializer PUBLIC src/Core/Math src/Core/EngineSettings)

add_library(SceneSerializer STATIC
    src/Core/SceneSerializer.cpp
    src/Core/SceneSerializer.h
)
target_include_directories(SceneSerializer PUBLIC src/Core)

add_library(Spline STATIC
    src/Core/Spline/SpatialSpline.cpp
)
target_include_directories(Spline PUBLIC src/Core/Math)

# --- v22 new modules (deterministic, renderer-free) ---
add_library(PCGv22 STATIC
    src/PCG/v22/InteriorGenerator.cpp
    src/PCG/v22/BridgeGenerator.cpp
    src/PCG/v22/StreetFurniture.cpp
)
target_include_directories(PCGv22 PUBLIC src)

add_library(PCGv22b STATIC
    src/PCG/v22b/DistrictTheming.cpp
    src/PCG/v22b/CityStyleProfile.cpp
)
target_include_directories(PCGv22b PUBLIC src)

add_library(AudioV22 STATIC
    src/Audio/v22/AudioV22.cpp
)
target_include_directories(AudioV22 PUBLIC src)

add_library(GameplayV22 STATIC
    src/Gameplay/v22/MissionRunner.cpp
    src/Gameplay/v22/PickupSpawner.cpp
)
target_include_directories(GameplayV22 PUBLIC src)

add_library(NavV22 STATIC
    src/World/Pathfinding/v22/GridNav.cpp
)
target_include_directories(NavV22 PUBLIC src)

add_library(SettingsV22 STATIC
    src/Core/EngineSettings/v22/QualityPresets.cpp
)
target_include_directories(SettingsV22 PUBLIC src)

add_library(WeaponsV22 STATIC
    src/Gameplay/Weapons/v22/BallisticsV22.cpp
    src/Gameplay/Weapons/v22/WeaponTuningV22.cpp
)
target_include_directories(WeaponsV22 PUBLIC src)

add_library(BuoyancyV22 STATIC
    src/Physics/Water/v22/BuoyancyV22.cpp
)
target_include_directories(BuoyancyV22 PUBLIC src)

add_library(PropsV22 STATIC
    src/PCG/v22c/PropLibrary.cpp
)
target_include_directories(PropsV22 PUBLIC src)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/AI/v22/TrafficVehicle.cpp")
    add_library(TrafficV22 STATIC
        src/AI/v22/TrafficVehicle.cpp
    )
    target_include_directories(TrafficV22 PUBLIC src)
endif()

if(BUILD_TESTING)
    add_executable(city_road_grid_tests CityRoadGridGenerator_tests.cpp)
    target_link_libraries(city_road_grid_tests PRIVATE CityRoadGridGenerator)
    add_test(NAME city_road_grid_tests COMMAND city_road_grid_tests)

    add_executable(building_generator_tests BuildingGenerator_tests.cpp)
    target_link_libraries(building_generator_tests PRIVATE BuildingGenerator)
    add_test(NAME building_generator_tests COMMAND building_generator_tests)

    add_executable(procedural_foliage_tests ProceduralFoliage_tests.cpp)
    target_link_libraries(procedural_foliage_tests PRIVATE ProceduralFoliage)
    add_test(NAME procedural_foliage_tests COMMAND procedural_foliage_tests)

    add_executable(terrain_partition_tests TerrainPartition_tests.cpp)
    target_link_libraries(terrain_partition_tests PRIVATE TerrainSystem)
    add_test(NAME terrain_partition_tests COMMAND terrain_partition_tests)

    add_executable(scene_serializer_tests SceneSerializer_tests.cpp)
    target_link_libraries(scene_serializer_tests PRIVATE SceneSerializer)
    add_test(NAME scene_serializer_tests COMMAND scene_serializer_tests)

    add_executable(gameplay_weapons_tests GameplayWeapons_tests.cpp)
    target_link_libraries(gameplay_weapons_tests PRIVATE GameplayWeapons)
    add_test(NAME gameplay_weapons_tests COMMAND gameplay_weapons_tests)

    add_executable(ai_tests AI_tests.cpp)
    target_link_libraries(ai_tests PRIVATE AICore)
    add_test(NAME ai_tests COMMAND ai_tests)

    add_executable(camera_tests Camera_tests.cpp)
    target_link_libraries(camera_tests PRIVATE CameraSystem)
    add_test(NAME camera_tests COMMAND camera_tests)

    add_executable(atmosphere_tests Atmosphere_tests.cpp)
    target_link_libraries(atmosphere_tests PRIVATE AtmosphereSystem)
    add_test(NAME atmosphere_tests COMMAND atmosphere_tests)

    add_executable(streaming_tests Streaming_tests.cpp)
    target_link_libraries(streaming_tests PRIVATE WorldStreaming)
    add_test(NAME streaming_tests COMMAND streaming_tests)

    add_executable(player_tests Player_tests.cpp)
    target_link_libraries(player_tests PRIVATE PlayerSystem)
    add_test(NAME player_tests COMMAND player_tests)

    add_executable(ragdoll_tests Ragdoll_tests.cpp)
    target_link_libraries(ragdoll_tests PRIVATE RagdollSystem)
    add_test(NAME ragdoll_tests COMMAND ragdoll_tests)

    add_executable(rehuman_tests ReHuman_tests.cpp)
    target_link_libraries(rehuman_tests PRIVATE ReHuman)
    add_test(NAME rehuman_tests COMMAND rehuman_tests)

    add_executable(v22_feature_tests v22_feature_tests.cpp)
    target_include_directories(v22_feature_tests PRIVATE src)
    target_link_libraries(v22_feature_tests PRIVATE SceneSerializer ProjectSerializer BuildingGenerator)
    add_test(NAME v22_feature_tests COMMAND v22_feature_tests)

    add_executable(v22pcgd_tests v22pcgd_tests.cpp)
    target_link_libraries(v22pcgd_tests PRIVATE PCGv22b PCGv22)
    add_test(NAME v22pcgd_tests COMMAND v22pcgd_tests)

    add_executable(v22d_streaming_tests v22d_streaming_tests.cpp)
    target_link_libraries(v22d_streaming_tests PRIVATE WorldStreaming)
    add_test(NAME v22d_streaming_tests COMMAND v22d_streaming_tests)

    add_executable(v22e_bench_tests v22e_bench_tests.cpp)
    target_include_directories(v22e_bench_tests PRIVATE tools/v22e)
    add_test(NAME v22e_bench_tests COMMAND v22e_bench_tests)

    add_executable(v22pcg_tests v22pcg_tests.cpp)
    target_link_libraries(v22pcg_tests PRIVATE PCGv22)
    add_test(NAME v22pcg_tests COMMAND v22pcg_tests)

    add_executable(v22c_audio_tests v22c_audio_tests.cpp)
    target_include_directories(v22c_audio_tests PRIVATE src)
    target_link_libraries(v22c_audio_tests PRIVATE AudioV22)
    add_test(NAME v22c_audio_tests COMMAND v22c_audio_tests)

    add_executable(v22f_gameplay_tests v22f_gameplay_tests.cpp)
    target_include_directories(v22f_gameplay_tests PRIVATE src)
    target_link_libraries(v22f_gameplay_tests PRIVATE GameplayV22 Spline)
    add_test(NAME v22f_gameplay_tests COMMAND v22f_gameplay_tests)

    add_executable(v22k_nav_tests v22k_nav_tests.cpp)
    target_include_directories(v22k_nav_tests PRIVATE src)
    target_link_libraries(v22k_nav_tests PRIVATE NavV22 CityRoadGridGenerator)
    add_test(NAME v22k_nav_tests COMMAND v22k_nav_tests)

    add_executable(v22r_f04_tests v22r_f04_tests.cpp)
    target_include_directories(v22r_f04_tests PRIVATE src)
    target_link_libraries(v22r_f04_tests PRIVATE TerrainSystem WorldStreaming NavV22 ProceduralFoliage InteractiveWorldMap)
    add_test(NAME v22r_f04_tests COMMAND v22r_f04_tests)
    add_executable(v22r_g05_tests v22r_g05_tests.cpp)
    target_include_directories(v22r_g05_tests PRIVATE src)
    target_link_libraries(v22r_g05_tests PRIVATE AICore AtmosphereSystem GameplayV22 WeaponsV22 BuoyancyV22 AudioV22 SettingsV22 PCGv22b Spline TrafficV22)
    add_test(NAME v22r_g05_tests COMMAND v22r_g05_tests)

    add_executable(v22g_presets_tests v22g_presets_tests.cpp)
    target_include_directories(v22g_presets_tests PRIVATE src)
    target_link_libraries(v22g_presets_tests PRIVATE SettingsV22)
    add_test(NAME v22g_presets_tests COMMAND v22g_presets_tests)

    add_executable(v22h_weapons_tests v22h_weapons_tests.cpp)
    target_include_directories(v22h_weapons_tests PRIVATE src)
    target_link_libraries(v22h_weapons_tests PRIVATE WeaponsV22)
    add_test(NAME v22h_weapons_tests COMMAND v22h_weapons_tests)

    add_executable(v22i_buoyancy_tests v22i_buoyancy_tests.cpp)
    target_include_directories(v22i_buoyancy_tests PRIVATE src)
    target_link_libraries(v22i_buoyancy_tests PRIVATE BuoyancyV22)
    add_test(NAME v22i_buoyancy_tests COMMAND v22i_buoyancy_tests)

    add_executable(v22m_props_tests v22m_props_tests.cpp)
    target_include_directories(v22m_props_tests PRIVATE src)
    target_link_libraries(v22m_props_tests PRIVATE PropsV22 CityRoadGridGenerator)
    add_test(NAME v22m_props_tests COMMAND v22m_props_tests)

# v22j traffic test - deterministic lane-following traffic unit tests.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/v22j_traffic_tests.cpp" AND TARGET TrafficV22)
    add_executable(v22j_traffic_tests v22j_traffic_tests.cpp)
    target_link_libraries(v22j_traffic_tests PRIVATE TrafficV22)
    add_test(NAME v22j_traffic_tests COMMAND v22j_traffic_tests)
endif()
endif()

if(WIN32)
    add_library(ag3d_lppe STATIC LPPE.cpp LPPEGpuMesh.cpp)
    target_include_directories(ag3d_lppe PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

    # --- Editor source files ---
    # Editor core + renderer integration + ImGui wrapper.
    #Renderer is included as source file below to avoid linker symbol resolution issues.
    set(EDITOR_SOURCES
        src/Editor/Main/EditorMain.cpp
        src/Editor/Main/EditorMain.h
        src/Editor/EditorApp.cpp
        src/Editor/EditorApp.h
        src/Editor/Tools/ReHumanPanel.cpp
        src/Editor/Tools/ReHumanPanel.h
        src/Renderer/Renderer.cpp
    )

    add_executable(ag3d_editor WIN32
        ${EDITOR_SOURCES}
        ag_world_editor.cpp
        ModelHierarchy.cpp
        OpenWorldScene.cpp
        OpenWorldProject.cpp
        WaterSimulation.cpp
        imgui.cpp
        imgui_draw.cpp
        imgui_tables.cpp
        imgui_widgets.cpp
        imgui_impl_dx12.cpp
        imgui_impl_win32.cpp
    )
    target_include_directories(ag3d_editor PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    src
)
    target_link_libraries(ag3d_editor PRIVATE
        ag3d_lppe
        TerrainSystem
        CityRoadGridGenerator
        BuildingGenerator
        ProceduralFoliage
        ReHuman
        SceneSerializer
        d3d12
        dxgi
        d3dcompiler
        comdlg32
        user32
        gdi32
        dwmapi
        imm32
    )

    # Release builds carry a program database as well. A renderer crash on a
    # GPU driver is hard to place without symbols, and the editor installs an
    # unhandled exception filter that reports the faulting address.
    if(MSVC)
        target_compile_options(ag3d_editor PRIVATE
            $<$<CONFIG:Release>:/Zi>
            $<$<CONFIG:RelWithDebInfo>:/Zi>
        )
        target_link_options(ag3d_editor PRIVATE
            $<$<CONFIG:Release>:/DEBUG:FULL>
            $<$<CONFIG:RelWithDebInfo>:/DEBUG:FULL>
        )
    endif()

    # Multi-config generators append a per-config subdirectory to
    # RUNTIME_OUTPUT_DIRECTORY, so pin every configuration to the same folder
    # to keep each shipped version self-contained in one directory.
    set_target_properties(ag3d_editor PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${AG3D_OUTPUT_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_DEBUG "${AG3D_OUTPUT_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELEASE "${AG3D_OUTPUT_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${AG3D_OUTPUT_DIR}"
        RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${AG3D_OUTPUT_DIR}"
    )
    # Post-build: copy dependent DLLs next to the executable using PowerShell
    add_custom_command(TARGET ag3d_editor POST_BUILD
        COMMAND powershell -noprofile -command "Copy-Item -Path '$<TARGET_FILE:PhysicsWater>' -Destination '$<TARGET_FILE_DIR:ag3d_editor>' -Force -ErrorAction SilentlyContinue"
        COMMAND powershell -noprofile -command "Copy-Item -Path '$<TARGET_FILE:PhysicsVehicles>' -Destination '$<TARGET_FILE_DIR:ag3d_editor>' -Force -ErrorAction SilentlyContinue"
    )
    # Post-build: ship the runtime shaders next to the executable so that a
    # version folder is a complete, self-contained build. The editor compiles
    # its shaders at start-up, and the shader directory lookup prefers a
    # "Shaders" folder next to the executable over the source tree.
    add_custom_command(TARGET ag3d_editor POST_BUILD
        COMMAND powershell -noprofile -command "New-Item -ItemType Directory -Path '$<TARGET_FILE_DIR:ag3d_editor>/Shaders' -Force | Out-Null; Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/*' -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders' -Recurse -Force -ErrorAction SilentlyContinue"
    )

    # The editor compiles its shaders at start-up from the "Shaders" folder next
    # to the executable, which takes priority over the source tree. The
    # POST_BUILD step above only fires when the editor relinks, so editing a
    # .hlsl and rebuilding left the OLD copy in place and shader changes
    # "weren't showing up". This always-run target refreshes the folder on every
    # build (including `--target ag3d_editor`) and is a dependency of the editor.
    add_custom_target(ag3d_copy_shaders ALL
        COMMAND powershell -noprofile -command "New-Item -ItemType Directory -Path '$<TARGET_FILE_DIR:ag3d_editor>/Shaders' -Force | Out-Null; Copy-Item -Path '${CMAKE_CURRENT_SOURCE_DIR}/src/Shaders/*' -Destination '$<TARGET_FILE_DIR:ag3d_editor>/Shaders' -Recurse -Force -ErrorAction SilentlyContinue"
        COMMENT "Refreshing runtime shaders (recursive, incl. v22 subfolders) next to ag3d_editor"
        VERBATIM
    )
    add_dependencies(ag3d_editor ag3d_copy_shaders)

    if(BUILD_TESTING)
        add_executable(lppe_tests LPPE_tests.cpp)
        target_link_libraries(lppe_tests PRIVATE ag3d_lppe)
        add_test(NAME lppe_tests COMMAND lppe_tests)

        add_executable(model_hierarchy_tests ModelHierarchy.cpp ModelHierarchy_tests.cpp)
        target_link_libraries(model_hierarchy_tests PRIVATE d3d12 dxgi)
        add_test(NAME model_hierarchy_tests COMMAND model_hierarchy_tests)

        add_executable(open_world_scene_tests OpenWorldScene.cpp OpenWorldScene_tests.cpp)
        target_link_libraries(open_world_scene_tests PRIVATE ag3d_lppe user32)
        add_test(NAME open_world_scene_tests COMMAND open_world_scene_tests)

        add_executable(open_world_project_tests OpenWorldScene.cpp OpenWorldProject.cpp OpenWorldProject_tests.cpp)
        target_link_libraries(open_world_project_tests PRIVATE user32)
        add_test(NAME open_world_project_tests COMMAND open_world_project_tests)

        add_executable(water_simulation_tests WaterSimulation.cpp WaterSimulation_tests.cpp)
        target_link_libraries(water_simulation_tests PRIVATE user32)
        add_test(NAME water_simulation_tests COMMAND water_simulation_tests)
    endif()
endif()
