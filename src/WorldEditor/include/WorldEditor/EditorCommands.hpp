#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wce {

// Unified Command Pattern Undo/Redo Stack for WorldEditor
class IEditorCommand {
public:
    virtual ~IEditorCommand() = default;
    virtual std::string label() const = 0;
    virtual void redo() = 0;
    virtual void undo() = 0;
};

class LambdaEditorCommand : public IEditorCommand {
public:
    LambdaEditorCommand(std::string lbl, std::function<void()> doFn, std::function<void()> undoFn)
        : label_(std::move(lbl)), redoFn_(std::move(doFn)), undoFn_(std::move(undoFn)) {}
    std::string label() const override { return label_; }
    void redo() override { if (redoFn_) redoFn_(); }
    void undo() override { if (undoFn_) undoFn_(); }

private:
    std::string label_;
    std::function<void()> redoFn_;
    std::function<void()> undoFn_;
};

class CommandStack {
public:
    void execute(std::unique_ptr<IEditorCommand> cmd) {
        cmd->redo();
        undoStack_.push_back(std::move(cmd));
        redoStack_.clear();
        if (undoStack_.size() > 128) undoStack_.erase(undoStack_.begin());
    }

    // Records an already-applied interactive stroke/drag without double-calling redo()
    void pushExecuted(std::unique_ptr<IEditorCommand> cmd) {
        undoStack_.push_back(std::move(cmd));
        redoStack_.clear();
        if (undoStack_.size() > 128) undoStack_.erase(undoStack_.begin());
    }

    bool canUndo() const noexcept { return !undoStack_.empty(); }
    bool canRedo() const noexcept { return !redoStack_.empty(); }
    std::size_t undoCount() const noexcept { return undoStack_.size(); }
    std::size_t redoCount() const noexcept { return redoStack_.size(); }

    void undo() {
        if (undoStack_.empty()) return;
        auto cmd = std::move(undoStack_.back());
        undoStack_.pop_back();
        cmd->undo();
        redoStack_.push_back(std::move(cmd));
    }

    void redo() {
        if (redoStack_.empty()) return;
        auto cmd = std::move(redoStack_.back());
        redoStack_.pop_back();
        cmd->redo();
        undoStack_.push_back(std::move(cmd));
    }

    // Jump to a specific undo stack depth (0 = undo everything, undoCount() = current)
    void jumpToUndoDepth(std::size_t targetDepth) {
        while (undoStack_.size() > targetDepth && !undoStack_.empty()) undo();
        while (undoStack_.size() < targetDepth && !redoStack_.empty()) redo();
    }

    void clear() {
        undoStack_.clear();
        redoStack_.clear();
    }

    std::string nextUndoLabel() const { return undoStack_.empty() ? "" : undoStack_.back()->label(); }
    std::string nextRedoLabel() const { return redoStack_.empty() ? "" : redoStack_.back()->label(); }

    std::vector<std::string> undoLabels() const {
        std::vector<std::string> out;
        out.reserve(undoStack_.size());
        for (const auto& c : undoStack_) out.push_back(c->label());
        return out;
    }

    std::vector<std::string> redoLabels() const {
        std::vector<std::string> out;
        out.reserve(redoStack_.size());
        for (auto it = redoStack_.rbegin(); it != redoStack_.rend(); ++it) out.push_back((*it)->label());
        return out;
    }

private:
    std::vector<std::unique_ptr<IEditorCommand>> undoStack_;
    std::vector<std::unique_ptr<IEditorCommand>> redoStack_;
};

} // namespace wce
