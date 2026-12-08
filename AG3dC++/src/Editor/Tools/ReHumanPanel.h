#pragma once

#include <memory>
#include <string>

// Forward declaration to avoid pulling in engine math types that conflict with DirectXMath
namespace ag3d::rehuman {
class ReHumanCharacter;
}

namespace ag3d::editor {

// Opaque state for the ReHuman editor tab. Keeping the implementation out of
// this header avoids pulling the engine math types into EditorApp.cpp, where
// their operators can conflict with DirectXMath's operator overloads.
struct ReHumanPanelState;

[[nodiscard]] std::shared_ptr<ReHumanPanelState> CreateReHumanPanelState();

// Sets where exported OBJ/MTL/.rehuman files are written. Typically the
// project's Models directory.
void SetReHumanPanelOutputDirectory(ReHumanPanelState& state, std::string directory);

// Sets the base template path for ReHuman (looks for base_male.obj/base_female.obj).
void SetReHumanPanelBaseTemplatePath(ReHumanPanelState& state, std::string path);

// Draws the ReHuman tab. Returns true if "Create in scene" was clicked and
// the character should be spawned. The ReHuman character is stored in the
// panel state and can be retrieved via GetReHumanCharacter().
[[nodiscard]] bool DrawReHumanPanel(ReHumanPanelState& state);

// Get the built ReHuman character from the panel state (valid after DrawReHumanPanel returns true)
[[nodiscard]] std::shared_ptr<ag3d::rehuman::ReHumanCharacter> GetReHumanCharacter(ReHumanPanelState& state);

} // namespace ag3d::editor
