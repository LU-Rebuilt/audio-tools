#include "main_window.h"

#include "appearance.h"

#include <QApplication>
#include <QIcon>
#include <QMenuBar>

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setOrganizationName("LU-Rebuilt");
    app.setApplicationName("LUAudioEditor");
    app.setApplicationDisplayName("LU Audio Editor");
    app.setApplicationVersion(AUDIO_TOOLS_VERSION);
    app.setWindowIcon(QIcon(":/audio-editor.png"));
    qt_common::applyAppearance();  // before the window is made
    audio_editor::MainWindow window;
    // For the packaging scripts: everything the program needs was found.
    if (app.arguments().contains("--check")) return 0;
    qt_common::addAppearanceMenu(window.menuBar());
    window.show();
    for (const QString& path : app.arguments().mid(1)) window.open(path);
    return app.exec();
}
