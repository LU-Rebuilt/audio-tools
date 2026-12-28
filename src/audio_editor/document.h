#pragma once
// One open file of any kind the editor knows, without user interface. A new kind of file is a
// new subclass here, a line in Document::open(), and a DocumentView for it (document_view.h).

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QUndoStack>

#include <memory>

namespace audio_editor {

class Document : public QObject {
    Q_OBJECT
public:
    ~Document() override;

    // Opens a file by what its extension says. Throws std::exception with a message to show.
    static std::unique_ptr<Document> open(const QString& path);
    // For open dialogs: every kind of file open() takes.
    static QString openFilter();

    QString path() const { return path_; }  // empty until it is saved for the first time
    QString title() const;
    bool modified() const { return !undo_.isClean(); }
    QUndoStack& undoStack() { return undo_; }

    // False: the program only shows this kind of file so far.
    virtual bool canEdit() const { return true; }

    // The file as it would be saved; an unedited one is byte for byte what was read.
    virtual QByteArray bytes() const = 0;
    virtual QString saveFilter() const = 0;
    virtual QString suffix() const = 0;
    // An unsaved document with the same contents.
    virtual std::unique_ptr<Document> duplicate() const = 0;

    // Writes the whole file or leaves the old one alone. Throws std::runtime_error.
    void save(const QString& to);

signals:
    void changed();  // contents, name or modified mark

protected:
    explicit Document(const QString& path, const QString& newName = {});
    QString path_;
    QString newName_;  // shown while there is no path

private:
    QUndoStack undo_;
};

QByteArray readFile(const QString& path);  // throws std::runtime_error

} // namespace audio_editor
