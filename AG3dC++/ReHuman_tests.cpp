#include "Characters/ReHuman/ReHumanAnimator.h"
#include "Characters/ReHuman/ReHumanCharacter.h"
#include "Characters/ReHuman/ReHumanGroom.h"
#include "Characters/ReHuman/ReHumanLod.h"
#include "Characters/ReHuman/ReHumanMaterials.h"
#include "Characters/ReHuman/ReHumanMesh.h"
#include "Characters/ReHuman/ReHumanPhysics.h"
#include "Characters/ReHuman/ReHumanSerializer.h"
#include "Characters/ReHuman/ReHumanSkeleton.h"
#include "Characters/ReHuman/ReHumanTypes.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

using namespace ag3d;
using namespace ag3d::rehuman;

int g_failures = 0;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++g_failures;
    }
}

[[nodiscard]] bool Near(float lhs, float rhs, float epsilon = 1.0e-3f) {
    return std::abs(lhs - rhs) <= epsilon;
}

[[nodiscard]] bool FiniteMesh(const ReHumanMesh& mesh) {
    for (const ReHumanVertex& vertex : mesh.vertices) {
        if (!IsFinite(vertex.position) || !IsFinite(vertex.normal)) {
            return false;
        }
        for (int index = 0; index < 4; ++index) {
            if (!std::isfinite(vertex.boneWeights[index])) {
                return false;
            }
        }
    }
    return true;
}

void TestDescriptorAndMetrics() {
    ReHumanDescriptor d = MakePreset("female", 1234u);
    Sanitize(d);
    Check(d.sex == Sex::Female, "female preset should be female");
    Check(d.heightMeters > 1.4f && d.heightMeters < 2.1f,
          "female preset height should be plausible");

    const ReHumanMetrics m = ComputeMetrics(d);
    Check(m.headHeight > 0.15f && m.headHeight < 0.30f, "head height should be human");
    Check(m.armLength > 0.4f && m.armLength < 0.9f, "arm length should be human");
    Check(m.legLength > 0.5f && m.legLength < 1.2f, "leg length should be human");
    Check(m.eyeSeparation > 0.03f, "eye separation should be positive");

    ReHumanDescriptor invalid;
    invalid.heightMeters = 0.1f;
    invalid.weightKg = 1000.0f;
    invalid.muscleMass = 5.0f;
    invalid.bodyFat = -2.0f;
    invalid.sleeveLength = 9.0f;
    Sanitize(invalid);
    Check(invalid.heightMeters >= 1.25f, "height should clamp to minimum");
    Check(invalid.weightKg <= 220.0f, "weight should clamp to maximum");
    Check(invalid.muscleMass >= 0.0f && invalid.muscleMass <= 1.0f,
          "muscle mass should clamp");
    Check(invalid.sleeveLength <= 1.0f, "sleeve length should clamp");

    for (const char* preset : {"male", "female", "athlete_male", "athlete_female",
                               "senior_male", "senior_female", "street_female",
                               "business_male"}) {
        ReHumanDescriptor presetDescriptor = MakePreset(preset, 7u);
        Sanitize(presetDescriptor);
        Check(presetDescriptor.heightMeters >= 1.25f,
              "preset should produce a valid height");
    }
}

void TestSkeleton() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 42u));
    Check(skeleton.IsBuilt(), "skeleton should build");
    Check(skeleton.BoneCount() == kReHumanBoneCount, "skeleton should expose 60 bones");

    Check(skeleton.Parent(ReHumanBone::Root) == ReHumanBone::Root,
          "root should parent itself");
    Check(skeleton.Parent(ReHumanBone::Hips) == ReHumanBone::Root,
          "hips should parent to root");
    Check(skeleton.Parent(ReHumanBone::Head) == ReHumanBone::Neck,
          "head should parent to neck");
    Check(skeleton.Parent(ReHumanBone::Jaw) == ReHumanBone::Head,
          "jaw should parent to head");
    Check(skeleton.Parent(ReHumanBone::LeftUpperLeg) == ReHumanBone::Hips,
          "left thigh should parent to hips");
    Check(skeleton.Parent(ReHumanBone::LeftFoot) == ReHumanBone::LeftLowerLeg,
          "left foot should parent to left shin");
    Check(skeleton.Parent(ReHumanBone::LeftIndex03) == ReHumanBone::LeftIndex02,
          "finger chain should be connected");

    for (std::size_t index = 0; index < kReHumanBoneCount; ++index) {
        const ReHumanBone bone = static_cast<ReHumanBone>(index);
        const Vector3 head = skeleton.RestHead(bone);
        Check(IsFinite(head), "bone head should be finite");
        if (bone != ReHumanBone::Root) {
            const float length = skeleton.RestLength(bone);
            Check(std::isfinite(length), "bone length should be finite");
        }
        Check(IsFinite(skeleton.RestDirection(bone)),
              "bone direction should be finite");
    }

    const float distance =
        skeleton.DistanceSquaredToBone(skeleton.RestHead(ReHumanBone::Head),
                                       ReHumanBone::Head);
    Check(distance >= 0.0f && std::isfinite(distance),
          "distance to bone should be finite");
}

void TestMesh() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 99u));
    ReHumanMeshGenerator generator;

    std::size_t previousTriangles = 0;
    for (LodLevel lod : {LodLevel::Cinematic, LodLevel::Hero, LodLevel::Gameplay,
                         LodLevel::Background, LodLevel::Proxy}) {
        ReHumanDescriptor d = MakePreset("male", 99u);
        const ReHumanMesh mesh = generator.Generate(d, skeleton, lod);
        std::string error;
        Check(mesh.Validate(&error), error.empty() ? "mesh should validate" : error.c_str());
        Check(FiniteMesh(mesh), "mesh vertices should be finite");
        Check(!mesh.vertices.empty(), "mesh should have vertices");
        Check(!mesh.indices.empty(), "mesh should have indices");
        Check(mesh.indices.size() % 3 == 0, "mesh indices should be triangles");
        Check(mesh.HasMaterial(ReHumanMaterialSlot::Skin),
              "mesh should contain skin");
        Check(mesh.HasMaterial(ReHumanMaterialSlot::TopGarment),
              "mesh should contain a top garment");
        Check(mesh.HasMaterial(ReHumanMaterialSlot::BottomGarment),
              "mesh should contain a bottom garment");
        Check(mesh.HasMaterial(ReHumanMaterialSlot::EyeSclera),
              "mesh should contain eyes");
        Check(mesh.bounds.maximum.y > mesh.bounds.minimum.y,
              "mesh bounds should be non-degenerate");
        if (previousTriangles > 0) {
            Check(mesh.TriangleCount() <= previousTriangles,
                  "triangle count should not increase with lower LOD");
        }
        previousTriangles = mesh.TriangleCount();
    }

    ReHumanDescriptor bald = MakePreset("male", 5u);
    bald.hairStyle = HairStyle::Bald;
    bald.facialHair = FacialHair::None;
    const ReHumanMesh baldMesh = generator.Generate(bald, skeleton, LodLevel::Hero);
    Check(baldMesh.Validate(), "bald mesh should validate");

    ReHumanDescriptor female = MakePreset("female", 6u);
    female.anatomy = AnatomyDetail::Full;
    const ReHumanMesh femaleMesh = generator.Generate(female, skeleton, LodLevel::Hero);
    Check(femaleMesh.Validate(), "female mesh should validate");
    Check(femaleMesh.HasMaterial(ReHumanMaterialSlot::Underwear),
          "female mesh should be covered by underwear");
}

void TestGroom() {
    ReHumanSkeleton skeleton;
    ReHumanDescriptor d = MakePreset("female", 11u);
    skeleton.Build(d);
    ReHumanGroom groom;
    groom.Generate(d, skeleton, LodLevel::Hero);
    Check(groom.Validate(), "groom should validate");
    Check(groom.guideCount > 0, "groom should generate guides");
    Check(groom.cardCount > 0, "groom should generate cards");
    Check(!groom.parts.empty(), "groom should generate parts");
    Check(groom.strandCountEstimate > 0, "groom should estimate strand count");

    ReHumanMesh mesh;
    groom.AppendToMesh(mesh, skeleton);
    Check(!mesh.submeshes.empty(), "groom should append submeshes");
    Check(mesh.HasMaterial(ReHumanMaterialSlot::Hair), "groom should add hair material");

    ReHumanDescriptor bald = MakePreset("male", 12u);
    bald.hairStyle = HairStyle::Bald;
    bald.facialHair = FacialHair::None;
    bald.eyebrowDensity = 0.0f;
    ReHumanGroom baldGroom;
    baldGroom.Generate(bald, skeleton, LodLevel::Hero);
    Check(baldGroom.Validate(), "bald groom should validate");
    Check(baldGroom.guideCount == 0, "bald character should have no scalp guides");
}

void TestAnimator() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 21u));
    ReHumanAnimator animator(&skeleton);
    animator.Reset();

    ReHumanAnimInput idle;
    for (int frame = 0; frame < 30; ++frame) {
        const ReHumanPose pose = animator.Step(1.0f / 60.0f, idle);
        for (const ReHumanBonePose& bone : pose.bones) {
            Check(IsFinite(bone.translation), "pose translation should be finite");
            Check(std::isfinite(bone.rotation.x) && std::isfinite(bone.rotation.w),
                  "pose rotation should be finite");
        }
    }
    Check(animator.State() == ReHumanAnimState::Idle, "idle input should be idle");

    ReHumanAnimInput walk;
    walk.forward = 1.0f;
    walk.speed = 4.0f;
    for (int frame = 0; frame < 120; ++frame) {
        static_cast<void>(animator.Step(1.0f / 60.0f, walk));
    }
    Check(animator.State() == ReHumanAnimState::Walk, "walk speed should select walk");

    ReHumanAnimInput sprint = walk;
    sprint.sprint = true;
    sprint.speed = 8.4f;
    for (int frame = 0; frame < 90; ++frame) {
        static_cast<void>(animator.Step(1.0f / 60.0f, sprint));
    }
    Check(animator.State() == ReHumanAnimState::Sprint, "sprint input should select sprint");

    ReHumanAnimInput crouch;
    crouch.crouch = true;
    for (int frame = 0; frame < 30; ++frame) {
        static_cast<void>(animator.Step(1.0f / 60.0f, crouch));
    }
    Check(animator.State() == ReHumanAnimState::CrouchIdle,
          "crouch input should select crouch idle");

    ReHumanAnimInput jump;
    jump.grounded = false;
    jump.verticalSpeed = 3.0f;
    for (int frame = 0; frame < 10; ++frame) {
        static_cast<void>(animator.Step(1.0f / 60.0f, jump));
    }
    Check(animator.State() == ReHumanAnimState::Jump, "airborne rising should select jump");

    const ReHumanAnimClip clip = animator.BakeClip(ReHumanAnimState::Walk, 1.0f, 30.0f);
    Check(clip.frames.size() == 30, "baked clip should contain the requested frames");
    Check(Near(clip.duration, 1.0f), "baked clip duration should match");
}

void TestAnimatorDeterminismAndVariation() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 21u));

    ReHumanAnimInput walk;
    walk.forward = 1.0f;
    walk.speed = 4.0f;

    ReHumanAnimInput idleInput;

    ReHumanAnimator a(&skeleton);
    a.SetSeed(1234u);
    a.Reset();
    ReHumanAnimator b(&skeleton);
    b.SetSeed(1234u);
    b.Reset();
    ReHumanAnimator d(&skeleton);
    d.SetSeed(1234u);
    d.Reset();
    ReHumanAnimator e(&skeleton);
    e.SetSeed(4321u);
    e.Reset();

    bool hipsDiffer = false;
    for (int frame = 0; frame < 120; ++frame) {
        const ReHumanPose pa = a.Step(1.0f / 60.0f, walk);
        const ReHumanPose pb = b.Step(1.0f / 60.0f, walk);
        for (std::size_t index = 0; index < kReHumanBoneCount; ++index) {
            Check(pa.bones[index].rotation.x == pb.bones[index].rotation.x,
                  "same seed must be bit-identical");
            Check(pa.bones[index].rotation.y == pb.bones[index].rotation.y,
                  "same seed must be bit-identical");
            Check(pa.bones[index].rotation.z == pb.bones[index].rotation.z,
                  "same seed must be bit-identical");
            Check(pa.bones[index].rotation.w == pb.bones[index].rotation.w,
                  "same seed must be bit-identical");
            Check(pa.bones[index].translation == pb.bones[index].translation,
                  "same seed must be bit-identical");
            Check(IsFinite(pa.bones[index].translation), "pose translation should be finite");
            Check(std::isfinite(pa.bones[index].rotation.x)
                      && std::isfinite(pa.bones[index].rotation.w),
                  "pose rotation should be finite");
        }
        const ReHumanPose pd = d.Step(1.0f / 60.0f, idleInput);
        const ReHumanPose pe = e.Step(1.0f / 60.0f, idleInput);
        if (pd.bones[BoneIndex(ReHumanBone::Hips)].translation.x
            != pe.bones[BoneIndex(ReHumanBone::Hips)].translation.x) {
            hipsDiffer = true;
        }
        Check(IsFinite(pd.bones[BoneIndex(ReHumanBone::Hips)].translation),
              "idle pose should be finite");
    }
    Check(hipsDiffer, "different seeds should produce different idle sway");
    Check(a.State() == ReHumanAnimState::Walk, "walk input should select walk");
}

void TestLookAtAndPush() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("male", 21u));

    ReHumanAnimator plain(&skeleton);
    plain.SetSeed(777u);
    plain.Reset();
    ReHumanAnimator aimed(&skeleton);
    aimed.SetSeed(777u);
    aimed.Reset();

    ReHumanAnimInput input;
    input.forward = 1.0f;
    input.speed = 4.0f;

    const ReHumanPose before = plain.Step(1.0f / 60.0f, input);
    input.lookTarget = Vector3{0.0f, 0.0f, 10.0f};  // straight ahead (+Z)
    const ReHumanPose after = aimed.Step(1.0f / 60.0f, input);
    Check(after.bones[BoneIndex(ReHumanBone::Head)].rotation.x
              != before.bones[BoneIndex(ReHumanBone::Head)].rotation.x,
          "look-at target should re-aim the head");
    Check(std::isfinite(after.bones[BoneIndex(ReHumanBone::Head)].rotation.x),
          "look-at head rotation should be finite");
    Check(std::isfinite(after.bones[BoneIndex(ReHumanBone::LeftEye)].rotation.z),
          "look-at eye rotation should be finite");

    // Push from the front (+Z): character braces, pose must change and stay finite.
    input.lookTarget.reset();
    input.push = 1.0f;
    input.pushDirection = {0.0f, 0.0f, 1.0f};
    const ReHumanPose pushed = plain.Step(1.0f / 60.0f, input);
    bool differs = false;
    for (std::size_t index = 0; index < kReHumanBoneCount; ++index) {
        Check(IsFinite(pushed.bones[index].translation), "pushed pose should be finite");
        if (pushed.bones[index].rotation.x != before.bones[index].rotation.x
            || pushed.bones[index].rotation.w != before.bones[index].rotation.w) {
            differs = true;
        }
    }
    Check(differs, "push should alter the pose");
}

void TestEmotionStatesBake() {
    ReHumanSkeleton skeleton;
    skeleton.Build(MakePreset("female", 5u));
    ReHumanAnimator animator(&skeleton);
    animator.Reset();

    const ReHumanAnimClip fear = animator.BakeClip(ReHumanAnimState::Fear, 1.0f, 30.0f);
    Check(fear.frames.size() == 30, "fear clip should bake 30 frames");
    Check(fear.name == "Fear", "fear clip should be named Fear");
    const ReHumanAnimClip joy = animator.BakeClip(ReHumanAnimState::Joy, 1.0f, 30.0f);
    Check(joy.name == "Joy", "joy clip should be named Joy");
    // Fear should crouch relative to idle; joy should lift.
    const ReHumanAnimClip idle = animator.BakeClip(ReHumanAnimState::Idle, 1.0f, 30.0f);
    float fearMinY = 0.0f;
    float joyMaxY = 0.0f;
    float idleY = 0.0f;
    for (const ReHumanPose& frame : fear.frames) {
        fearMinY = std::min(fearMinY,
                            frame.bones[BoneIndex(ReHumanBone::Hips)].translation.y);
    }
    for (const ReHumanPose& frame : joy.frames) {
        joyMaxY = std::max(joyMaxY,
                           frame.bones[BoneIndex(ReHumanBone::Hips)].translation.y);
    }
    for (const ReHumanPose& frame : idle.frames) {
        idleY = frame.bones[BoneIndex(ReHumanBone::Hips)].translation.y;
    }
    Check(fearMinY < idleY - 0.01f, "fear clip should crouch the hips");
    Check(joyMaxY > idleY + 0.005f, "joy clip should lift the hips");
}

void TestSerializer() {
    ReHumanDescriptor original = MakePreset("business_male", 0x12345678u);
    original.hasGlasses = true;
    original.facialHair = FacialHair::Beard;
    original.facialHairDensity = 0.7f;
    original.skinColor = {0.51f, 0.35f, 0.24f};
    original.irisColor = {0.22f, 0.33f, 0.18f};
    original.anatomy = AnatomyDetail::Basic;

    const std::string text = SerializeDescriptor(original);
    Check(text.find("ReHuman") != std::string::npos, "serialized text should have magic");

    ReHumanDescriptor restored;
    Check(DeserializeDescriptor(text, restored), "descriptor should deserialize");
    Check(restored.seed == original.seed, "seed should round-trip");
    Check(restored.name == original.name, "name should round-trip");
    Check(restored.sex == original.sex, "sex should round-trip");
    Check(restored.build == original.build, "build should round-trip");
    Check(restored.ancestry == original.ancestry, "ancestry should round-trip");
    Check(Near(restored.heightMeters, original.heightMeters, 1.0e-5f),
          "height should round-trip");
    Check(Near(restored.skinColor.x, original.skinColor.x, 1.0e-5f),
          "skin color should round-trip");
    Check(restored.hasGlasses, "accessory flags should round-trip");
    Check(restored.facialHair == FacialHair::Beard, "facial hair should round-trip");
    Check(restored.anatomy == AnatomyDetail::Basic, "anatomy should round-trip");

    Check(!DeserializeDescriptor("not a rehuman file", restored),
          "invalid text should be rejected");

    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "rehuman_tests";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const std::string path = (directory / "roundtrip.rehuman").string();
    Check(SaveDescriptor(path, original), "descriptor should save");
    ReHumanDescriptor loaded;
    Check(LoadDescriptor(path, loaded), "descriptor should load");
    Check(loaded.name == original.name, "saved descriptor name should match");
}

void TestExportAndCharacter() {
    ReHumanCharacter character;
    Check(character.BuildPreset("male", 314u, LodLevel::Hero),
          "character should build from preset");
    Check(character.IsBuilt(), "character should report built");

    const auto stats = character.GetStats();
    Check(stats.valid, "stats should report valid");
    Check(stats.vertices > 0, "stats should count vertices");
    Check(stats.triangles > 0, "stats should count triangles");
    Check(stats.bones == kReHumanBoneCount, "stats should count bones");
    Check(stats.guides > 0, "stats should count hair guides");
    Check(stats.estimatedMilliseconds > 0.0f, "stats should estimate cost");

    ReHumanAnimInput input;
    input.forward = 1.0f;
    input.speed = 4.0f;
    for (int frame = 0; frame < 60; ++frame) {
        static_cast<void>(character.Update(1.0f / 60.0f, input));
    }
    Check(character.Animator().State() == ReHumanAnimState::Walk,
          "character update should drive the animator");

    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "rehuman_tests";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    const std::string objPath = (directory / "hero.obj").string();
    Check(character.ExportObj(objPath), "character should export OBJ");
    Check(std::filesystem::exists(objPath), "exported OBJ should exist");
    Check(std::filesystem::exists((directory / "hero.mtl").string()),
          "exported MTL should exist");

    std::ifstream obj(objPath);
    std::string line;
    bool sawVertex = false;
    bool sawFace = false;
    bool sawMaterial = false;
    while (std::getline(obj, line)) {
        if (line.rfind("v ", 0) == 0) sawVertex = true;
        if (line.rfind("f ", 0) == 0) sawFace = true;
        if (line.rfind("usemtl ", 0) == 0) sawMaterial = true;
    }
    Check(sawVertex, "OBJ should contain vertices");
    Check(sawFace, "OBJ should contain faces");
    Check(sawMaterial, "OBJ should reference materials");

    const std::string savePath = (directory / "hero.rehuman").string();
    Check(character.Save(savePath), "character should save");

    ReHumanCharacter loaded;
    Check(loaded.Load(savePath), "character should load");
    Check(loaded.GetStats().valid, "loaded character should be valid");
    Check(loaded.Descriptor().name == character.Descriptor().name,
          "loaded descriptor should match");
}

void TestLodAndBudget() {
    Check(SelectLod(2.0f, 0.8f) == LodLevel::Cinematic,
          "close-up should select cinematic");
    Check(SelectLod(20.0f, 0.3f) == LodLevel::Hero, "mid-range should select hero");
    Check(SelectLod(300.0f, 0.0f) == LodLevel::Proxy, "far distance should select proxy");
    Check(SelectLod(20.0f, 0.3f, true) == LodLevel::Cinematic,
          "cinematic mode should force cinematic");

    const ReHumanLodTier& cinematic = GetLodTier(LodLevel::Cinematic);
    const ReHumanLodTier& proxy = GetLodTier(LodLevel::Proxy);
    Check(cinematic.estimatedMilliseconds > proxy.estimatedMilliseconds,
          "cinematic should be more expensive than proxy");

    const ReHumanBudgetReport report = EvaluateBudget(1, LodLevel::Cinematic);
    Check(report.characterCount == 1, "budget report should echo character count");
    Check(report.recommendedLod != LodLevel::Cinematic,
          "cinematic should be downgraded without permission");
    Check(report.estimatedMilliseconds > 0.0f, "budget should estimate cost");

    const ReHumanBudgetReport crowd = EvaluateBudget(200, LodLevel::Hero);
    Check(crowd.recommendedLod != LodLevel::Hero,
          "large crowd should downgrade the LOD");
}

void TestPhysics() {
    ReHumanSkeleton skeleton;
    ReHumanDescriptor d = MakePreset("female", 77u);
    skeleton.Build(d);
    ReHumanGroom groom;
    groom.Generate(d, skeleton, LodLevel::Gameplay);

    ReHumanHairDynamics hair;
    hair.Initialize(groom, skeleton);
    Check(hair.IsInitialized(), "hair dynamics should initialize");
    Check(hair.GuideCount() > 0, "hair dynamics should track guides");

    for (int frame = 0; frame < 120; ++frame) {
        hair.Step(1.0f / 60.0f, {0.0f, 0.0f, 1.5f}, {0.4f, 0.0f, 0.2f});
    }
    for (const auto& guide : hair.Points()) {
        for (const Vector3& point : guide) {
            Check(IsFinite(point), "hair point should remain finite");
        }
    }

    ReHumanSecondaryMotion motion;
    motion.Reset();
    for (int frame = 0; frame < 60; ++frame) {
        motion.Step(1.0f / 60.0f, {0.0f, 0.0f, 2.0f}, {0.2f, 0.0f, 0.0f});
    }
    Check(IsFinite(motion.Offset()), "secondary motion should remain finite");
    Check(Length(motion.Offset()) <= 0.6f, "secondary motion should stay bounded");
}

void TestMaterials() {
    ReHumanDescriptor d = MakePreset("female", 5u);
    d.skinSubsurface = 0.8f;
    d.freckles = 0.4f;
    const ReHumanMaterialSet materials = BuildMaterials(d);
    Check(materials.skin.subsurface > 0.7f, "material should carry subsurface");
    Check((materials.features & ReHumanShaderFeature::SubsurfaceScattering) != 0,
          "subsurface feature should be enabled");
    Check((materials.features & ReHumanShaderFeature::HairCards) != 0,
          "hair card feature should be enabled");
    Check(materials.eye.wetness >= 0.0f && materials.eye.wetness <= 1.0f,
          "eye wetness should be normalised");
}

} // namespace

int main() {
    TestDescriptorAndMetrics();
    TestSkeleton();
    TestMesh();
    TestGroom();
    TestAnimator();
    TestAnimatorDeterminismAndVariation();
    TestLookAtAndPush();
    TestEmotionStatesBake();
    TestSerializer();
    TestExportAndCharacter();
    TestLodAndBudget();
    TestPhysics();
    TestMaterials();

    if (g_failures == 0) {
        std::cout << "All ReHuman tests passed.\n";
        return 0;
    }
    std::cerr << g_failures << " ReHuman test(s) failed.\n";
    return 1;
}
