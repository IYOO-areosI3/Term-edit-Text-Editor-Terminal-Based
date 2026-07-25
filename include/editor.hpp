// editor.hpp -- ties Terminal + Document + View + Input together, owns
// modes, selection, clipboard, search, and the damage-based renderer.
#pragma once
#include "terminal.hpp"
#include "document.hpp"
#include "view.hpp"
#include "input.hpp"
#include <optional>
#include <string>
#include <vector>
#include <chrono>

enum class Mode { Edit, Search, Command, GotoLine, Help, ConfirmQuit, Helper, Word };

// perm command: how the current buffer may be touched from within termedit.
enum class FilePerm { Editable, NotEditable, ReadOnly };

class Editor {
public:
    explicit Editor(Terminal& term);

    bool openFile(const std::string& path); // may be empty for a scratch buffer
    void run();

private:
    Terminal& term_;
    Document doc_;
    View view_;
    Pos cursor_{};
    std::optional<Pos> selAnchor_;
    Mode mode_ = Mode::Edit;
    std::string prompt_;
    std::string statusMsg_;
    bool showLineNumbers_ = true;
    std::string clipboard_;
    std::string searchTerm_;
    bool running_ = true;
    bool mouseSelecting_ = false;
    bool skipEnsureVisible_ = false;
    std::vector<std::string> lastFrame_;
    bool forceFullRedraw_ = true;
    std::chrono::steady_clock::time_point lastAutosave_;
    size_t editsSinceAutosave_ = 0;
    bool hadRecoveryPrompt_ = false;

    // perm command / extensions (Command Mode: "perm", "ext")
    FilePerm filePerm_ = FilePerm::Editable;
    bool extHelpEnabled_ = false;
    bool extWordEnabled_ = false;
    int cmdListPage_ = 0;
    std::vector<std::pair<std::string, std::string>> savedWords_; // code -> word

    // input
    void handleEvent(const InputEvent& e);
    void handleKey(const KeyEvent& k);
    void handleKeyEdit(const KeyEvent& k);
    void handleKeyPrompt(const KeyEvent& k);
    void handleMouse(const MouseEvent& m);
    void handleResize();
    void handleTick();

    // navigation
    void moveTo(Pos p, bool extendSelection);
    void moveLeft(bool sel); void moveRight(bool sel);
    void moveUp(bool sel); void moveDown(bool sel);
    void moveHome(bool sel); void moveEnd(bool sel);
    void movePageUp(bool sel); void movePageDown(bool sel);
    void moveBufferStart(bool sel); void moveBufferEnd(bool sel);
    void ensureCursorVisible();

    // editing
    bool hasSelection() const;
    std::pair<Pos, Pos> selectionRange() const;
    void clearSelection();
    void deleteSelectionIfAny();
    void typeChar(char32_t cp);
    void typeNewline();
    void doBackspace();
    void doDelete();
    void doCut();
    void doCopy();
    void doPaste();
    void doUndo();
    void doRedo();
    void selectAll();

    // files
    bool doSave(const std::string& asPath);
    void autosaveTick();
    std::string recoveryPath() const;

    // search / command
    void enterMode(Mode m, const std::string& initialPrompt = "");
    void cancelPrompt();
    void submitPrompt();
    void runCommand(const std::string& cmd);
    void doFindNext(bool wrap);
    bool isEditable() const { return filePerm_ == FilePerm::Editable; }

    // Command Mode extensions ("ext help" / "ext word")
    void runHelperCommand(const std::string& cmd);
    void runWordCommand(const std::string& cmd);
    void tryExpandWordAtCursor();
    void addWord(const std::string& word, const std::string& code);
    void openTerminal();
    void compileFile();

    // rendering
    void render();
    void setStatus(const std::string& s) { statusMsg_ = s; }
    int cursorVisualCol() const;
    Pos posFromScreen(int termX, int termY) const;

    void copyToSystemClipboard(const std::string& text);
};
