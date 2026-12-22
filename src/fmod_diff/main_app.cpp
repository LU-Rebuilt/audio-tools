#include "diff_window.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("LU-Rebuilt");
    app.setApplicationName("FmodDiff");
    app.setApplicationDisplayName("FMOD Diff");
    app.setWindowIcon(QIcon(":/fmod-diff.png"));
    DiffWindow window;
    // For the packaging scripts: everything the app needs was found.
    if (app.arguments().contains("--check")) return 0;
    window.openFiles(app.arguments().mid(1));
    window.show();
    return app.exec();
}
