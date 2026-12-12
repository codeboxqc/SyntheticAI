
#include "application/studio_app.hpp"

int main(int /*argc*/, char** /*argv*/) {
    studio::StudioApp app;
    if (!app.initialize()) return 1;
    app.run();
    app.shutdown();
    return 0;
}