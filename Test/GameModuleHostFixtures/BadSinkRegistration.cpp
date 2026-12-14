#include "FConsoleManager.h"
void BadSinkRegistration() { FConsoleManager::Get().RegisterConsoleVariableSink([] {}); }
