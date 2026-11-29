#pragma once

#include "Framework/Core/CoreMinimal.h"

namespace Ailu::Editor
{
    // EditorApp owns this state. Visible panels retain local navigation; only the current owner may drive the shared live preview.
    class GraphicsAnalyzerPreviewState
    {
    public:
        bool Claim(u64 owner_id)
        {
            if (owner_id == 0u)
                return false;
            if (_owner_id != owner_id)
            {
                _owner_id = owner_id;
                ++_revision;
            }
            return true;
        }
        bool Release(u64 owner_id)
        {
            if (!IsOwner(owner_id))
                return false;
            _owner_id = 0u;
            ++_revision;
            return true;
        }
        bool IsOwner(u64 owner_id) const { return owner_id != 0u && _owner_id == owner_id; }
        u64 Revision() const { return _revision; }

    private:
        u64 _owner_id = 0u;
        u64 _revision = 0u;
    };

    Ref<GraphicsAnalyzerPreviewState> GetGraphicsAnalyzerPreviewState();
}
