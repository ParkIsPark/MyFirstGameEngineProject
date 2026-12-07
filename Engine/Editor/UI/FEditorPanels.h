#pragma once
class EditorEngine;
class AActor;
int EditorViewportShading();
void SetEditorViewportShading(int value);
void LoadEditorViewportShading();
class FEditorToolbar { public: explicit FEditorToolbar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorMenuBar { public: explicit FEditorMenuBar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorBottomTabs { public: explicit FEditorBottomTabs(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorStatusBar { public: explicit FEditorStatusBar(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorOutliner { public: explicit FEditorOutliner(EditorEngine& editor) : editor_(editor) {} void Draw(); static bool IsActorHidden(const AActor* actor); private: EditorEngine& editor_; };
class FEditorContentBrowser { public: explicit FEditorContentBrowser(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
class FEditorDetailsPanel { public: explicit FEditorDetailsPanel(EditorEngine& editor) : editor_(editor) {} void Draw(); private: EditorEngine& editor_; };
