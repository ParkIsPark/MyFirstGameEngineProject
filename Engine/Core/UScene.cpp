#include "UScene.h"

UScene::UScene()
    : width(1024), height(1024)
{
}

UScene::~UScene()
{
    for (AActor* actor : Actors)
    {
        delete actor;
    }
}
