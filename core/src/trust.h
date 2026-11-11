// Approval of where a scene sends its output.
//
// A scene can come from anyone (import, a colleague), and like a post-process command its
// destinations are not trusted just because they're in it: a network output could send the
// video to any server, an output file name could write outside the folder the user exports
// to, and an MKV attachment could copy any local or network file into the output. Those run
// only once approved on this PC (<store>/trusted-destinations.json). Reflekt Studio approves
// what the user types or picks, and asks before approving one that arrived in a scene.
#pragma once

#include <filesystem>
#include <string>

namespace rk {

// kind: "file" (an output.file name pattern), "network" (an output.network URL) or
// "attachment" (an MKV attachment path). Values are compared exactly, before tokens expand.
bool is_destination_kind(const std::string& kind);
bool is_destination_trusted(const std::filesystem::path& store, const std::string& kind, const std::string& value);
bool set_destination_trusted(const std::filesystem::path& store, const std::string& kind, const std::string& value,
                             bool trusted, std::string& err);

// False for values that are safe from any scene: an output file name that stays in the
// folder the host exports to ({host_path}..., or {host_dir}/... with no ".." step).
bool destination_needs_approval(const std::string& kind, const std::string& value);

}  // namespace rk
