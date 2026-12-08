#pragma once

#include "ReHumanMesh.h"
#include "ReHumanSkeleton.h"
#include "ReHumanTypes.h"

#include <string>

namespace ag3d::rehuman {

// Plain-text, human-readable character format. The header is versioned so
// future fields can be added without breaking existing project files.
[[nodiscard]] std::string SerializeDescriptor(const ReHumanDescriptor& descriptor);
[[nodiscard]] bool DeserializeDescriptor(const std::string& text, ReHumanDescriptor& out);

[[nodiscard]] bool SaveDescriptor(const std::string& path, const ReHumanDescriptor& descriptor);
[[nodiscard]] bool LoadDescriptor(const std::string& path, ReHumanDescriptor& out);

// Export a complete static mesh (body + clothing + groom cards) as OBJ + MTL.
// The OBJ contains skin weights as comments so a DCC/importer can rebuild the
// binding, while the engine-side ReHumanCharacter keeps the live skeleton.
[[nodiscard]] bool ExportObj(const std::string& path,
                             const ReHumanMesh& mesh,
                             const ReHumanSkeleton& skeleton,
                             const ReHumanDescriptor& descriptor);

} // namespace ag3d::rehuman
