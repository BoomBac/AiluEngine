#pragma once
#ifndef __UTILS_H__
#define __UTILS_H__

#include "Framework/Common/StringUtils.h"
#include "Framework/Common/StringConversion.h"
#include "Framework/Common/ThreadName.h"
#include "Framework/Core/StringEncoding.h"
#include "Framework/Core/Containers/Map.h"

namespace Ailu
{
    AILU_API const HashMap<std::thread::id, String> &GetAllThreadNameMap();
}

#endif // !UTILS_H__
