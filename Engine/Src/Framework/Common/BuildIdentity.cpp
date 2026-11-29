#include "Framework/Common/BuildIdentity.h"

namespace Ailu
{
    std::string DescribeBuildIdentity(const BuildIdentity &identity, bool json)
    {
        if (json)
            return identity._identity_json;
        return std::string(identity._component) + " " + identity._product_version + " (" + identity._configuration + ", " + identity._architecture +
               ", " + identity._compiler + ", revision=" + identity._source_revision + ", dirty=" + identity._source_dirty + ")";
    }
}
