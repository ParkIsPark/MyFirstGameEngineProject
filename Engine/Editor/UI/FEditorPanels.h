#pragma once
#include <string>
#include <vector>
class EditorEngine;
class AActor;
class UWorld;
int EditorViewportShading();
void SetEditorViewportShading(int value);
void LoadEditorViewportShading();
class FEditorToolbar { public: explicit FEditorToolbar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorMenuBar { public: explicit FEditorMenuBar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorBottomTabs { public: explicit FEditorBottomTabs(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorStatusBar { public: explicit FEditorStatusBar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorOutliner { public: explicit FEditorOutliner(EditorEngine& editor) : editor_(editor) {} void Draw(); static bool IsActorHidden(const AActor* actor); static void RestoreHidden(UWorld* world, const std::vector<std::string>& names, const std::vector<int>& indices = {}); private: EditorEngine& editor_; };
class FEditorContentBrowser { public: explicit FEditorContentBrowser(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorDetailsPanel { public: explicit FEditorDetailsPanel(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
