#pragma once
class FModuleRegistrar;
class IGameModule {
public:
    virtual ~IGameModule() = default;
    virtual void Startup(FModuleRegistrar&) = 0;
    virtual void Shutdown() {}
};
#ifdef GAME_BUILD
// Monolithic game registration uses this process-lifetime token, never nullptr.
inline void* GetStaticGameModuleOwner() { static char token; return &token; }
#define IMPLEMENT_GAME_MODULE(T) IGameModule* CreateGameModuleStatic() { return new T(); }
#else
#define IMPLEMENT_GAME_MODULE(T) extern "C" __declspec(dllexport) IGameModule* CreateGameModule() { return new T(); }
#endif
