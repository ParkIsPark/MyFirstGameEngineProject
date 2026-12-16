#include "FFileDialog.h"
#include <cassert>
#include <stdexcept>
#pragma comment(lib, "user32.lib")

int main()
{
    FFileDialog::Queue queue; int owner=0, other=0, calls=0; std::string status;
    queue.Request(17,&owner,true);
    assert(queue.Consume(17,&owner).empty() && calls==0);
    queue.Run([&](bool lua) { assert(lua); ++calls; return std::filesystem::path(L"C:/asset.lua"); },status);
    assert(calls==1 && queue.Consume(17,&other).empty() && queue.Consume(18,&owner).empty());
    assert(queue.Consume(17,&owner)==std::filesystem::path(L"C:/asset.lua"));
    assert(queue.Consume(17,&owner).empty());
    queue.Request(20,&owner,false);
    queue.Run([](bool lua) -> std::filesystem::path { assert(!lua); throw std::runtime_error("test failure"); },status);
    assert(status.find("test failure")!=std::string::npos && queue.Consume(20,&owner).empty());
    queue.Request(21,&owner,false); queue.Run([](bool) { return std::filesystem::path(L"C:/asset.obj"); },status);
    queue.DiscardResult(); assert(queue.Consume(21,&owner).empty());
    queue.Request(22,&owner,false); queue.Run([](bool) { return std::filesystem::path{}; },status);
    assert(queue.Consume(22,&owner).empty());
}
