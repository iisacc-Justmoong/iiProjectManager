#include <iiProjectManager/ProjectManager.h>

int main() {
    const auto permissions = iiProjectManager::Capabilities::editor();
    return permissions.read && permissions.editProject ? 0 : 1;
}
