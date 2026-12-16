#pragma once

#include "Framework/Common/Path.h"
#include "Render/Mesh.h"

namespace Ailu
{
    struct MeshEmbeddedMaterialDocument;

    // Transactional: ambiguity leaves all input materials unchanged.
    AILU_API bool ResolveEmbeddedMaterialIdentities(Vector<Render::Mesh::ImportedMaterialInfo> &materials,
        const Vector<MeshEmbeddedMaterialDocument> &persisted, bool has_source_identity, String &error);
    AILU_API bool ResolveEmbeddedMaterialIdentitiesForDocument(Render::Mesh &mesh, const Path &document_path,
                                                              String &error);
}
