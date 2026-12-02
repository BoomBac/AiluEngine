#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Objects/Object.h"
#include <iostream>
#include <stdexcept>

using namespace Ailu;

int main()
{
    Allocator::Init();
    LogMgr::Init();
    ObjectId initial_id = kInvalidObjectId;
    {
        Object initial("registry warmup");
        initial_id = initial.ID();
        if (ObjectRegister::Get().Find(initial_id) != &initial)
            return 1;
    }

    Allocator::Shutdown();
    try
    {
        Object after_allocator_shutdown("std storage registry");
        if (after_allocator_shutdown.ID() == initial_id || ObjectRegister::Get().Find(after_allocator_shutdown.ID()) != &after_allocator_shutdown)
            throw std::runtime_error("ObjectRegister access depended on the shut down Allocator");
    }
    catch (const std::exception &error)
    {
        std::cerr << "ObjectRegistryShutdownSmoke FAIL: " << error.what() << '\n';
        LogMgr::Shutdown();
        return 1;
    }

    LogMgr::Shutdown();
    std::cout << "ObjectRegistryShutdownSmoke PASS\n";
    return 0;
}
