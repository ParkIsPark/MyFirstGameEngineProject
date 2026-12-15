#pragma once
#include "../Input/FInputState.h"
#include <glm/glm.hpp>
#include <vector>
#include <algorithm>
struct FPointerEvent { glm::vec2 pos{}; int button = -1; bool insideClip = true; };
struct FKeyEvent { int key = 0; int mods = 0; };
struct FInputSnapshot {
    glm::vec2 cursor{}; bool down[3]{}, pressed[3]{}, released[3]{}; bool pointerCancelled = false, perEventPointer = false;
    glm::vec2 scroll{}; bool keyboardBlocked = false, finalKeyboardBlocked = false, finalPointerAllowed = true;
    std::vector<FKeyEvent> keyDowns, keyUps;
    std::vector<FInputEdge> edges;
    std::vector<unsigned> chars; FInputState world;
};

// Blocked keyboard releases clear held-key state; pointer releases still cancel a capture off-screen.
inline void FilterWidgetInputSnapshot(FInputSnapshot& snapshot, bool keyboardAllowed, bool pointerAllowed, bool editorFocusMayChange = false) {
    snapshot.finalKeyboardBlocked=!keyboardAllowed || editorFocusMayChange; snapshot.finalPointerAllowed=pointerAllowed;
    if (!keyboardAllowed || editorFocusMayChange) { snapshot.keyboardBlocked = true; snapshot.keyDowns.clear(); snapshot.chars.clear(); }
    if (!pointerAllowed) { snapshot.cursor = {-1.0e9f, -1.0e9f}; snapshot.pointerCancelled = true; if(!snapshot.perEventPointer) for(auto& edge:snapshot.edges) edge.pointerAllowed=false; for (bool& edge : snapshot.pressed) edge = false; }
}

// Conservative one-frame grace for editor clicks outside the viewport and Tab focus navigation.
inline void FilterEditorWidgetInput(FInputSnapshot& snapshot, bool wantTextInput, bool wantCaptureKeyboard,
                                    bool viewportFocused, bool pointerAllowed, bool editorNavigationActive = false,
                                    bool editorFocusPending = false, bool gameFocus = false) {
    if (snapshot.perEventPointer && !snapshot.edges.empty()) {
        bool blocked=wantTextInput || (!viewportFocused && wantCaptureKeyboard) || editorFocusPending;
        for (auto& edge : snapshot.edges) {
            if (edge.mouse && edge.pressed && !edge.pointerAllowed) blocked=true;
            if (!edge.mouse) {
                constexpr int tab=258, enter=257, space=32, keypadEnter=335;
                if (!edge.character && edge.pressed && ((edge.code==tab && !gameFocus) ||
                    (editorNavigationActive && (edge.code==enter || edge.code==keypadEnter || edge.code==space)))) blocked=true;
                edge.keyboardAllowed=!blocked;
            }
        }
        FilterWidgetInputSnapshot(snapshot, !(wantTextInput || (!viewportFocused && wantCaptureKeyboard) || editorFocusPending), pointerAllowed);
        snapshot.finalKeyboardBlocked=blocked;
        return;
    }
    const bool editorClick = snapshot.perEventPointer ? std::any_of(snapshot.edges.begin(),snapshot.edges.end(),[](const FInputEdge& e){ return e.mouse && e.pressed && !e.pointerAllowed; }) : !pointerAllowed && (snapshot.pressed[0] || snapshot.pressed[1] || snapshot.pressed[2]);
    constexpr int kGlfwKeyTab = 258, kGlfwKeyEnter = 257, kGlfwKeySpace = 32, kGlfwKeyKeypadEnter = 335;
    const bool focusNavigation = std::any_of(snapshot.keyDowns.begin(), snapshot.keyDowns.end(),
        [=](const FKeyEvent& event) {
            return (event.key == kGlfwKeyTab && !gameFocus) || (editorNavigationActive &&
                (event.key == kGlfwKeyEnter || event.key == kGlfwKeyKeypadEnter || event.key == kGlfwKeySpace));
        });
    FilterWidgetInputSnapshot(snapshot, !(wantTextInput || (!viewportFocused && wantCaptureKeyboard)),
                              pointerAllowed, editorClick || focusNavigation || editorFocusPending);
}
