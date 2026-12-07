#pragma once
#include "RHIDefinitions.h"
#include <cstdint>
#include <memory>
#include <string>
class FRHIDevice;
std::unique_ptr<FRHIDevice> CreateRHIDevice(ERHIBackend, std::uint64_t generation, std::string& error);
