#include "EditorApp.h"

int main(int argc, char** argv) {
    ixion::EditorApp app{};
    const ixion::EditorLaunchOptions opts = ixion::EditorApp::ParseArgs(argc, argv);
    if (!app.Initialize(opts)) {
        return 1;
    }
    return app.Run();
}
