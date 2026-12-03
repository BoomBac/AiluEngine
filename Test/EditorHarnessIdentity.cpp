#include "Framework/Common/BuildIdentity.h"

namespace Ailu
{
    // Shared Editor code asks for this contract; the test executable retains its own generated component identity.
    const BuildIdentity &GetEditorTestHarnessBuildIdentity();
    const BuildIdentity &GetEditorBuildIdentity() { return GetEditorTestHarnessBuildIdentity(); }
}
