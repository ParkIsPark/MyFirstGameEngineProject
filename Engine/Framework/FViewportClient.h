#pragma once
class FSceneRenderer;
class EditorEngine;
class GameEngine;
class FViewportClient {
public:
    virtual ~FViewportClient() = default;
    virtual void Draw(FSceneRenderer& renderer) = 0;
};
class FEditorViewportClient final : public FViewportClient {
public:
    explicit FEditorViewportClient(EditorEngine& engine) : engine_(engine) {}
    void Draw(FSceneRenderer& renderer) override;
private:
    EditorEngine& engine_;
};
class FGameViewportClient final : public FViewportClient {
public:
    explicit FGameViewportClient(GameEngine& engine) : engine_(engine) {}
    void Draw(FSceneRenderer& renderer) override;
private:
    GameEngine& engine_;
};
