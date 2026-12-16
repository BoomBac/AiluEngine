#pragma once

#include "Framework/Interface/IParser.h"

namespace Ailu
{
    AILU_API Scope<IMeshParser> CreateMeshParser(EMeshLoader loader);
}
