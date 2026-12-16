#pragma once

#include "Object.h"
#include "generated/SerializeObject.gen.h"

namespace Ailu
{
    class FArchive;

    ACLASS()
    class AILU_API SerializeObject : public Object
    {
        GENERATED_BODY()

    public:
        virtual ~SerializeObject() = default;
        virtual void Serialize(FArchive &archive);
        virtual void Deserialize(FArchive &archive);
        virtual void PostDeserialize() {}
    };
}
