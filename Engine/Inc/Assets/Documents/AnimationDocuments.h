#pragma once

#include "Assets/AssetDocumentHeader.h"
#include "Objects/Object.h"
#include "Animation/AnimationEvent.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/Clip.h"
#include "Animation/BlendSpace.h"
#include "Framework/Math/ALMath.hpp"
#include "Framework/Math/Guid.h"

#include "generated/AnimationDocuments.gen.h"

namespace Ailu
{
    class FArchive;

    ASTRUCT()
    struct AILU_API AnimationVectorKeyDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Vector3f _value = Vector3f::kZero;
    };

    ASTRUCT()
    struct AILU_API AnimationQuaternionKeyDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Quaternion _value;
    };

    ASTRUCT()
    struct AILU_API AnimationClipTrackDocument
    {
        GENERATED_BODY()

        APROPERTY()
        u16 _joint_index = 0u;
        APROPERTY()
        Vector<AnimationVectorKeyDocument> _position_keys;
        APROPERTY()
        Vector<AnimationQuaternionKeyDocument> _rotation_keys;
        APROPERTY()
        Vector<AnimationVectorKeyDocument> _scale_keys;
    };

    ASTRUCT()
    struct AILU_API AnimationSpriteFrameDocument
    {
        GENERATED_BODY()

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        Guid _sprite = Guid::EmptyGuid();
    };

    ASTRUCT()
    struct AILU_API AnimationEventDocument
    {
        GENERATED_BODY()

        // Preserve only the historical empty-object enum encoding; canonical values remain strict.
        void Deserialize(FArchive &ar);

        APROPERTY()
        f32 _time = 0.0f;
        APROPERTY()
        u32 _event_id = 0u;
        APROPERTY()
        EAnimationEventKind _kind = EAnimationEventKind::kCosmetic;
    };

    ACLASS()
    class AILU_API AnimationClipAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        String _clip_name;
        APROPERTY()
        u32 _frame_count = 0u;
        APROPERTY()
        f32 _duration = 0.0f;
        APROPERTY()
        f32 _frame_rate = 30.0f;
        APROPERTY()
        f32 _frame_duration = 0.0f;
        APROPERTY()
        bool _is_looping = true;
        APROPERTY()
        RootMotionSettings _root_motion;
        APROPERTY()
        Guid _skeleton = Guid::EmptyGuid();
        APROPERTY()
        Guid _preview_mesh_guid = Guid::EmptyGuid();
        APROPERTY()
        Vector<AnimationClipTrackDocument> _tracks;
        APROPERTY()
        Vector<AnimationSpriteFrameDocument> _sprite_frames;
        APROPERTY()
        Vector<AnimationEventDocument> _events;
    };

    ACLASS()
    class AILU_API AnimationControllerAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<AnimationParameterDesc> _parameters;
        APROPERTY()
        Vector<AnimationState> _states;
        APROPERTY()
        Vector<AnimationTransition> _transitions;
        APROPERTY()
        Vector<u16> _any_state_transitions;
        APROPERTY()
        u16 _entry_state = kInvalidAnimationState;
    };

    ACLASS()
    class AILU_API BlendSpaceAssetDocument : public Object
    {
        GENERATED_BODY()

    public:
        APROPERTY()
        AssetDocumentHeader _header;
        APROPERTY()
        Vector<BlendSpaceSample> _samples;
        APROPERTY()
        Vector2f _x_range = Vector2f(0.0f, 1.0f);
        APROPERTY()
        Vector2f _y_range = Vector2f(0.0f, 1.0f);
        APROPERTY()
        bool _is_2d = false;
    };
}
