#include "document_view.h"

#include "fmod_view.h"
#include "seq_view.h"

namespace audio_editor {

DocumentView* DocumentView::create(std::unique_ptr<Document> document, Services& services) {
    if (auto* seq = qobject_cast<SeqDocument*>(document.get())) {
        document.release();
        return new SeqView(std::unique_ptr<SeqDocument>(seq), services);
    }
    if (auto* fmod = qobject_cast<FmodDocument*>(document.get())) {
        document.release();
        return new FmodView(std::unique_ptr<FmodDocument>(fmod), services);
    }
    qFatal("a kind of document without a view");
}

} // namespace audio_editor
