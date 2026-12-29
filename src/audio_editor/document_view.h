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

    // Shows what is about to be saved, where that needs a look. False: do not save.
    virtual bool confirmSave(const QString& /*path*/) { return true; }
    virtual void save(const QString& path) { document_->save(path); }
    // Whether the game can do with it, on request.
    virtual bool canCheck() const { return false; }
    virtual void check() {}

signals:
    void failed(const QString& text);  // to show

protected:
    DocumentView(std::unique_ptr<Document> document, Services& services)
        : services_(services), document_(std::move(document)) {}
    Services& services_;

private:
    std::unique_ptr<Document> document_;
};

} // namespace audio_editor
