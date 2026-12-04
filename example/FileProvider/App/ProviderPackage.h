#pragma once
#include <iiProjectManager/ProjectManager.h>
#include <filesystem>
#include <functional>
#include <stop_token>

namespace iiProjectManagerFileProvider {
struct CopyProgress { std::uint64_t copied = 0, total = 0; };

// Application-owned bridge: all package file reads, writes and publication
// delegate to the native file provider. The Project SDK stays independent.
class ProviderPackage final : public iiProjectManager::PackagePort {
public:
    explicit ProviderPackage(std::filesystem::path absolutePackagePath);
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return root_; }
    [[nodiscard]] std::string read(std::string_view relativePath,std::size_t maximumBytes) const override;
    [[nodiscard]] std::string sha256(std::string_view bytes) const override;
    [[nodiscard]] std::string utcNow() const override;
    void publish(const std::optional<std::string>& expectedManifest,
                 std::span<const iiProjectManager::PackageObject> immutableObjects,
                 std::string_view replacementManifest) override;
    [[nodiscard]] iiProjectManager::Resolution resolve(const iiProjectManager::Resource& resource) const override;

    // Copies through provider devices in bounded chunks; it never changes or
    // overwrites the source. Metadata membership is a separate Project commit.
    void importFile(const std::filesystem::path& source,std::string_view assetRelativePath,
                    std::stop_token stop = {},std::function<void(CopyProgress)> progress = {});
    // Explicitly opening/creating this disposable projection never changes the
    // project's canonical manifest, goal, schema or graph.
    [[nodiscard]] std::shared_ptr<iiProjectManager::SemanticIndex> openIndex(bool create) const;
private:
    std::filesystem::path root_;
};
} // namespace iiProjectManagerFileProvider
