#pragma once
#include "ProjectManager.h"
#include <map>

namespace iiProjectManager::detail {
struct DocumentRef { std::string path, digest; };
struct DecodedManifest { Manifest value; std::map<std::string, DocumentRef> documents; };
struct Documents { std::map<std::string, std::string> content; };
struct HistoryRecord { HistoryEntry entry; std::optional<DocumentRef> previous; };

[[nodiscard]] DecodedManifest decodeManifest(std::string_view text);
[[nodiscard]] std::string encodeManifest(const Manifest& value, const std::map<std::string, DocumentRef>& refs,
                                         std::string_view previous = {});
[[nodiscard]] Documents encodeDocuments(const Snapshot& snapshot);
[[nodiscard]] std::string encodeHistory(const HistoryRecord& record);
[[nodiscard]] HistoryRecord decodeHistory(std::string_view text);
void decodeHeader(const Documents& docs, Snapshot& snapshot);
void decodeGraph(std::string_view text, Snapshot& snapshot);
[[nodiscard]] std::string mergeObjects(std::string_view previous, std::string_view replacement);
[[nodiscard]] bool validRelativePath(std::string_view path, std::string_view prefix);
[[nodiscard]] bool validDigest(std::string_view digest);
} // namespace iiProjectManager::detail
