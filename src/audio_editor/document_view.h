#pragma once
// What a tab shows of a document. Every kind of file has its own subclass, made by create().

#include "document.h"
#include "player.h"
#include "sound_library.h"

#include <QWidget>

namespace audio_editor {

// What all views share; it belongs to the main window.
struct Services {
    SoundLibrary library;
    Player player;
};

class DocumentView : public QWidget {
    Q_OBJECT
public:
    static DocumentView* create(std::unique_ptr<Document> document, Services& services);

    Document& document() { return *document_; }

    virtual void play() = 0;
    virtual void stop() = 0;
    virtual void soundsChanged() = 0;  // the library has another folder

protected:
    DocumentView(std::unique_ptr<Document> document, Services& services)
        : services_(services), document_(std::move(document)) {}
    Services& services_;

private:
    std::unique_ptr<Document> document_;
};

} // namespace audio_editor
