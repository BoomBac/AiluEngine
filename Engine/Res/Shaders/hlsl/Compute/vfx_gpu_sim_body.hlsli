static const uint kAliveIn = 0u;
static const uint kAliveOut = 1u;
static const uint kFree = 2u;
static const uint kRequested = 3u;
static const uint kAccepted = 4u;
static const uint kDied = 5u;
static const uint kDropped = 6u;
static const uint kInvalid = 7u;
static const uint kSerialLo = 8u;
static const uint kSerialHi = 9u;
static const uint kReserveBase = 10u;
static const uint kFirstSerialLo = 11u;
static const uint kFirstSerialHi = 12u;
static const uint kSpawnedTotal = 13u;
static const uint kDiedTotal = 14u;
static const uint kDroppedTotal = 15u;
static const uint kAliveFlag = 0x80000000u;

uint Hash(uint value)
{
    value ^= value >> 16u;
    value *= 0x7feb352du;
    value ^= value >> 15u;
    value *= 0x846ca68bu;
    return value ^ (value >> 16u);
}

uint2 AddSerial(uint2 serial, uint increment)
{
    const uint lo = serial.x + increment;
    return uint2(lo, serial.y + uint(lo < serial.x));
}

float Random01(uint2 serial, uint dimension)
{
    const uint hash = Hash(Hash(_VfxSeedShape.x ^ serial.x) ^ Hash(_VfxSeedShape.y ^ serial.y) ^ Hash(dimension + 0x9e3779b9u));
    return float(hash >> 8u) * (1.0f / 16777216.0f);
}

float3 NormalizeSafe(float3 value)
{
    const float magnitude = length(value);
    return magnitude > 1.0e-8f ? value / magnitude : float3(0.0f, 1.0f, 0.0f);
}

bool FiniteParticle(GpuParticleState p)
{
    return all(isfinite(p._position)) && all(isfinite(p._velocity)) && isfinite(p._age) && isfinite(p._lifetime) &&
           all(isfinite(p._base_color)) && all(isfinite(p._base_size)) && isfinite(p._rotation) && isfinite(p._angular_velocity);
}

void UpdateParticle(inout GpuParticleState p, float dt)
{
    p._velocity += _VfxAcceleration.xyz * dt;
    p._velocity *= exp(-_VfxStep.y * dt);
    p._position += p._velocity * dt;
    p._rotation += p._angular_velocity * dt;
    p._age += dt;
}

float3 WindNormalize(float3 direction)
{
    const float length_sq = dot(direction,direction);
    return all(isfinite(direction)) && isfinite(length_sq) && length_sq > 1.0e-12f
        ? direction * rsqrt(length_sq) : 0.0f;
}

float WindNonNegative(float x)
{
    return isfinite(x) ? max(0.0f,x) : 0.0f;
}

// Exact semantic mirror of Scene/WindField.h::EvaluateGlobalWind. No cloud speed scale.
float3 EvaluateGpuGlobalWind(float3 world_pos)
{
    if (_VfxWindAdvection.w <= 0.0f || !all(isfinite(world_pos)))
        return 0.0f;
    const float3 direction = WindNormalize(_VfxWindDirectionSpeed.xyz);
    if (dot(direction,direction) <= 0.5f)
        return 0.0f;
    const float speed = WindNonNegative(_VfxWindDirectionSpeed.w);
    const float gst = WindNonNegative(_VfxWindGust.x);
    const float frequency = WindNonNegative(_VfxWindGust.y);
    const float turbulence = WindNonNegative(_VfxWindGust.z);
    const float phase = isfinite(_VfxWindGust.w) ? _VfxWindGust.w : 0.0f;
    const float3 advected = world_pos - (all(isfinite(_VfxWindAdvection.xyz)) ? _VfxWindAdvection.xyz : 0.0f);
    const float current_speed = speed * max(0.0f,1.0f + gst * sin(phase+dot(advected,direction)*frequency));
    float3 velocity = direction * current_speed;
    if (turbulence > 0.0f && current_speed > 0.0f)
    {
        float3 side = cross(float3(0,1,0),direction);
        if (dot(side,side) < 1.0e-6f)
            side = cross(float3(1,0,0),direction);
        side = WindNormalize(side);
        const float3 lift = WindNormalize(cross(direction,side));
        const float side_phase = phase*1.7f+dot(advected,side)*frequency*1.3f;
        const float lift_phase = phase*2.3f+dot(advected,lift)*frequency*1.1f;
        const float amplitude = current_speed*turbulence*0.25f;
        velocity += side*(sin(side_phase)*amplitude);
        velocity += lift*(cos(lift_phase)*amplitude*0.6f);
    }
    return all(isfinite(velocity)) ? velocity : 0.0f;
}

void UpdateParticleModules(inout GpuParticleState p,float dt)
{
    p._velocity += _VfxAcceleration.xyz * dt;
    p._velocity *= exp(-_VfxStep.y * dt);
    if (_VfxWindAdvection.w > 0.0f)
        p._velocity = lerp(p._velocity,EvaluateGpuGlobalWind(p._position),1.0f-exp(-_VfxWindAdvection.w*dt));
    p._position += p._velocity*dt;
    if (_VfxPlane.x > 0.5f && p._position.y < _VfxPlane.y)
    {
        p._position.y = _VfxPlane.y;
        if (p._velocity.y < 0.0f)
            p._velocity.y = -p._velocity.y * saturate(_VfxPlane.z);
    }
    p._rotation += p._angular_velocity * dt;
    p._age += dt;
}

void ReturnFree(uint slot)
{
    uint index;
    InterlockedAdd(_VfxCounters[kFree], 1u, index);
    _VfxFree[index] = slot;
}

void AppendAlive(uint slot)
{
    uint index;
    InterlockedAdd(_VfxCounters[kAliveOut], 1u, index);
    _VfxAliveOut[index] = slot;
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuInit(CSInput input)
{
    uint i = input.DispatchThreadID.x;
    if (i < _VfxTickInfo.x)
    {
        _VfxFree[i] = i;
        _VfxAliveIn[i] = 0u;
        _VfxAliveOut[i] = 0u;
        _VfxState[i] = (GpuParticleState)0;
        if (i < 4096u)
            _VfxSpawnFlags[i] = 0u;
    }
    if (i < 16u)
        _VfxCounters[i] = i == kFree ? _VfxTickInfo.x : 0u;
#ifdef VFX_GPU_SPARSE
    if (i == 0u)
    {
        _VfxDispatchArgs[0] = 1u; // One guarded group even for empty pools.
        _VfxDispatchArgs[1] = 1u;
        _VfxDispatchArgs[2] = 1u;
    }
#endif
}

[numthreads(1, 1, 1)]
void GpuTickReset(CSInput input)
{
    _VfxCounters[kAliveOut] = 0u;
    _VfxCounters[kRequested] = 0u;
    _VfxCounters[kAccepted] = 0u;
    _VfxCounters[kDied] = 0u;
    _VfxCounters[kDropped] = 0u;
    _VfxCounters[kInvalid] = 0u;
}

void GpuUpdateInternal(CSInput input,bool modules)
{
    uint i = input.DispatchThreadID.x;
    if (i >= min(_VfxCounters[kAliveIn], _VfxTickInfo.x))
        return;
    const uint slot = _VfxAliveIn[i];
    if (slot >= _VfxTickInfo.x)
    {
        InterlockedAdd(_VfxCounters[kInvalid], 1u);
        return;
    }
    GpuParticleState p = _VfxState[slot];
    if (modules)
        UpdateParticleModules(p,_VfxStep.x);
    else
        UpdateParticle(p,_VfxStep.x);
    if (!FiniteParticle(p) || p._age >= p._lifetime)
    {
        if (!FiniteParticle(p))
            InterlockedAdd(_VfxCounters[kInvalid], 1u);
        InterlockedAdd(_VfxCounters[kDied], 1u);
        ReturnFree(slot);
        return;
    }
    _VfxState[slot] = p;
    AppendAlive(slot);
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuUpdate(CSInput input) { GpuUpdateInternal(input,false); }

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuUpdateModules(CSInput input) { GpuUpdateInternal(input,true); }

[numthreads(1, 1, 1)]
void GpuPrepareSpawn(CSInput input)
{
    const uint available = _VfxCounters[kFree];
    const uint accepted = min(available, min(_VfxTickInfo.z, min(_VfxTickInfo.y, 4096u)));
    _VfxCounters[kRequested] = _VfxTickInfo.y;
    _VfxCounters[kAccepted] = accepted;
    _VfxCounters[kDropped] = _VfxTickInfo.y - accepted;
    _VfxCounters[kReserveBase] = available - accepted;
    _VfxCounters[kFree] = available - accepted;
    const uint2 serial = uint2(_VfxCounters[kSerialLo], _VfxCounters[kSerialHi]);
    _VfxCounters[kFirstSerialLo] = serial.x;
    _VfxCounters[kFirstSerialHi] = serial.y;
    const uint2 next_serial = AddSerial(serial, accepted);
    _VfxCounters[kSerialLo] = next_serial.x;
    _VfxCounters[kSerialHi] = next_serial.y;
}

float BirthOffset(uint i)
{
    // Binary search the planner's sorted, nonempty ranges in accepted order.
    uint lo = 0u;
    uint hi = _VfxTickInfo.w;
    while (lo < hi)
    {
        const uint mid = lo + (hi - lo) / 2u;
        const VfxSpawnRange range = _VfxBirthRanges[mid];
        if (i < range._first)
            hi = mid;
        else if (i - range._first >= range._count)
            lo = mid + 1u;
        else
            return clamp(range._birth_offset + float(i - range._first) * range._birth_interval, 0.0f, _VfxStep.x);
    }
    return -1.0f;
}

void GpuSpawnInternal(CSInput input,bool modules)
{
    const uint i = input.DispatchThreadID.x;
    if (i >= _VfxCounters[kAccepted])
        return;
    const uint slot = _VfxFree[_VfxCounters[kReserveBase] + i];
    if (slot >= _VfxTickInfo.x)
    {
        _VfxSpawnFlags[i] = 0xffffffffu;
        InterlockedAdd(_VfxCounters[kInvalid], 1u);
        return;
    }
    const float offset = BirthOffset(i);
    if (offset < 0.0f)
    {
        _VfxSpawnFlags[i] = slot;
        InterlockedAdd(_VfxCounters[kInvalid], 1u);
        return;
    }
    const uint2 serial = AddSerial(uint2(_VfxCounters[kFirstSerialLo], _VfxCounters[kFirstSerialHi]), i);
    GpuParticleState p = (GpuParticleState)0;
    float3 local_pos = 0.0f;
    float3 direction = NormalizeSafe(_VfxDirectionSpeed.xyz);
    if (_VfxSeedShape.z == 2u)
    {
        const float3 half_size = _VfxBoxSize.xyz * 0.5f;
        local_pos = (float3(Random01(serial, 0u), Random01(serial, 1u), Random01(serial, 2u)) * 2.0f - 1.0f) * half_size;
        if (_VfxSeedShape.w == 1u)
        {
            const float3 areas = 4.0f * float3(half_size.y * half_size.z, half_size.x * half_size.z, half_size.x * half_size.y);
            const float total = 2.0f * (areas.x + areas.y + areas.z);
            if (total > 0.0f)
            {
                const float face = Random01(serial, 3u) * total;
                if (face < areas.x) local_pos.x = half_size.x;
                else if (face < 2.0f * areas.x) local_pos.x = -half_size.x;
                else if (face < 2.0f * areas.x + areas.y) local_pos.y = half_size.y;
                else if (face < 2.0f * (areas.x + areas.y)) local_pos.y = -half_size.y;
                else if (face < 2.0f * (areas.x + areas.y) + areas.z) local_pos.z = half_size.z;
                else local_pos.z = -half_size.z;
            }
        }
    }
    else if (_VfxSeedShape.z == 1u)
    {
        // Uniform solid angle; cbrt maps a uniform sample to uniform volume density.
        const float z = Random01(serial, 0u) * 2.0f - 1.0f;
        const float azimuth = Random01(serial, 1u) * 6.283185307179586f;
        const float radial = sqrt(max(0.0f, 1.0f - z * z));
        const float radius = _VfxShapeParams.x * (_VfxSeedShape.w == 1u ? 1.0f : pow(Random01(serial, 2u), 1.0f / 3.0f));
        local_pos = radius * float3(radial * cos(azimuth), z, radial * sin(azimuth));
    }
    else if (_VfxSeedShape.z == 3u || _VfxSeedShape.z == 4u)
    {
        // CPU uses the same disk/rim origin for cone and circle. Cone only changes direction.
        const float radius = _VfxShapeParams.x * (_VfxSeedShape.w == 1u ? 1.0f : sqrt(Random01(serial, 0u)));
        const float angle = Random01(serial, 1u) * 6.283185307179586f;
        local_pos = float3(radius * cos(angle), 0.0f, radius * sin(angle));
        if (_VfxSeedShape.z == 3u)
        {
            const float cosine = 1.0f - Random01(serial, 2u) * (1.0f - cos(clamp(_VfxShapeParams.y, 0.0f, 1.570796326794897f)));
            const float sine = sqrt(max(0.0f, 1.0f - cosine * cosine));
            const float azimuth = Random01(serial, 3u) * 6.283185307179586f;
            direction = NormalizeSafe(float3(sine * cos(azimuth), cosine, sine * sin(azimuth)));
        }
    }
    const float speed = lerp(_VfxLifetimeSpeed.z, _VfxLifetimeSpeed.w, Random01(serial, 4u));
    const float3 velocity = direction * speed + _VfxBirthVelocity.xyz;
    if (_VfxStep.w > 0.5f)
    {
        p._position = local_pos;
        p._velocity = velocity;
    }
    else
    {
        p._position = mul(_VfxEmitterToWorld, float4(local_pos, 1.0f)).xyz;
        // Preserve scalar speed under emitter scale, exactly as CPU world-space birth does.
        if (all(_VfxBirthVelocity.xyz == 0.0f))
            p._velocity = NormalizeSafe(mul((float3x3)_VfxEmitterToWorld, direction)) * speed;
        else
            p._velocity = NormalizeSafe(mul((float3x3)_VfxEmitterToWorld, velocity)) * length(velocity);
    }
    p._base_size = float2(lerp(_VfxSizeRanges.x, _VfxSizeRanges.y, Random01(serial, 5u)),
                          lerp(_VfxSizeRanges.z, _VfxSizeRanges.w, Random01(serial, 6u)));
    p._base_color = _VfxColor;
    p._lifetime = lerp(_VfxLifetimeSpeed.x, _VfxLifetimeSpeed.y, Random01(serial, 7u));
    p._rotation = lerp(_VfxRotation.x, _VfxRotation.y, Random01(serial, 8u));
    p._angular_velocity = _VfxStep.z;
    p._seed = Hash(Hash(_VfxSeedShape.x ^ serial.x) ^ Hash(_VfxSeedShape.y ^ serial.y));
    p._serial_lo = serial.x;
    p._serial_hi = serial.y;
    const float remaining=max(0.0f, _VfxStep.x - offset);
    if (modules)
        UpdateParticleModules(p,remaining);
    else
        UpdateParticle(p,remaining);
    const bool finite = FiniteParticle(p);
    if (!finite)
        InterlockedAdd(_VfxCounters[kInvalid], 1u);
    const bool alive = finite && p._age < p._lifetime;
    if (alive)
        _VfxState[slot] = p;
    // Store both survival and original slot before any free stack append starts.
    _VfxSpawnFlags[i] = slot | (alive ? kAliveFlag : 0u);
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuSpawn(CSInput input) { GpuSpawnInternal(input,false); }

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuSpawnModules(CSInput input) { GpuSpawnInternal(input,true); }

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuSpawnCompact(CSInput input)
{
    const uint i = input.DispatchThreadID.x;
    if (i >= _VfxCounters[kAccepted])
        return;
    const uint flags = _VfxSpawnFlags[i];
    const uint slot = flags & ~kAliveFlag;
    if (slot >= _VfxTickInfo.x)
        return;
    if ((flags & kAliveFlag) != 0u)
        AppendAlive(slot);
    else
    {
        ReturnFree(slot);
        InterlockedAdd(_VfxCounters[kDied], 1u);
    }
}

[numthreads(1, 1, 1)]
void GpuFinalize(CSInput input)
{
    _VfxCounters[kAliveIn] = _VfxCounters[kAliveOut];
    _VfxCounters[kSpawnedTotal] += _VfxCounters[kAccepted];
    _VfxCounters[kDiedTotal] += _VfxCounters[kDied];
    _VfxCounters[kDroppedTotal] += _VfxCounters[kDropped];
#ifdef VFX_GPU_SPARSE
    const uint alive = min(_VfxCounters[kAliveIn], _VfxTickInfo.x);
    _VfxDispatchArgs[0] = max(1u,(alive+VFX_GPU_THREADGROUP_WIDTH-1u)/VFX_GPU_THREADGROUP_WIDTH);
    _VfxDispatchArgs[1] = 1u;
    _VfxDispatchArgs[2] = 1u;
#endif
}

[numthreads(1, 1, 1)]
void GpuViewPrepare(CSInput input)
{
    _VfxArgs[0] = 6u;
    _VfxArgs[1] = 0u;
    _VfxArgs[2] = 0u;
    _VfxArgs[3] = 0u;
    _VfxArgs[4] = 0u;
}

bool SphereInPlane(float3 center, float radius, float4 plane)
{
    return dot(plane, float4(center, 1.0f)) + radius * length(plane.xyz) >= 0.0f;
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuViewCull(CSInput input)
{
    const uint i = input.DispatchThreadID.x;
    if (i >= min(_VfxCountersRead[kAliveIn], _VfxTickInfo.x))
        return;
    const uint slot = _VfxAliveRead[i];
    if (slot >= _VfxTickInfo.x)
        return;
    const GpuParticleState p = _VfxStateRead[slot];
    const float radius = 0.5f * length(p._base_size);
    const float4 r0 = _VfxViewProj[0];
    const float4 r1 = _VfxViewProj[1];
    const float4 r2 = _VfxViewProj[2];
    const float4 r3 = _VfxViewProj[3];
    // D3D clip space is x,y [-w,+w], z [0,w], independent of reversed depth.
    if (!SphereInPlane(p._position, radius, r3 + r0) || !SphereInPlane(p._position, radius, r3 - r0) ||
        !SphereInPlane(p._position, radius, r3 + r1) || !SphereInPlane(p._position, radius, r3 - r1) ||
        !SphereInPlane(p._position, radius, r2) || !SphereInPlane(p._position, radius, r3 - r2))
        return;
    uint output;
    InterlockedAdd(_VfxArgs[1], 1u, output);
    _VfxVisibleIndices[output] = slot;
}

// The existing M1 cull stays separate so the simple world billboard path pays no extra
// per-particle transform or shape/curve work. This variant conservatively covers every
// renderer in the emitter, including a stretched billboard with a thin base size.
[numthreads(VFX_GPU_THREADGROUP_WIDTH, 1, 1)]
void GpuViewCullExtended(CSInput input)
{
    const uint i = input.DispatchThreadID.x;
    if (i >= min(_VfxCountersRead[kAliveIn], _VfxTickInfo.x))
        return;
    const uint slot = _VfxAliveRead[i];
    if (slot >= _VfxTickInfo.x)
        return;
    const GpuParticleState p = _VfxStateRead[slot];
    float3 center = p._position;
    float3 velocity = p._velocity;
    float2 size = max(0.0f, _VfxViewInfo.y) * p._base_size;
    if (_VfxViewInfo.x > 0.5f)
    {
        center = mul(_VfxEmitterToWorld, float4(center, 1.0f)).xyz;
        velocity = mul((float3x3)_VfxEmitterToWorld, velocity);
        size *= _VfxViewScale.xy;
    }
    if (_VfxViewInfo.z > 0.5f)
        size.y += min(length(velocity), 100.0f);
    const float mesh_radius = _VfxViewInfo.w * max(size.x,size.y);
    const float radius = max(0.5f * length(size),mesh_radius);
    const float4 r0 = _VfxViewProj[0];
    const float4 r1 = _VfxViewProj[1];
    const float4 r2 = _VfxViewProj[2];
    const float4 r3 = _VfxViewProj[3];
    if (!SphereInPlane(center, radius, r3 + r0) || !SphereInPlane(center, radius, r3 - r0) ||
        !SphereInPlane(center, radius, r3 + r1) || !SphereInPlane(center, radius, r3 - r1) ||
        !SphereInPlane(center, radius, r2) || !SphereInPlane(center, radius, r3 - r2))
        return;
    uint output;
    InterlockedAdd(_VfxArgs[1], 1u, output);
    _VfxVisibleIndices[output] = slot;
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH,1,1)]
void GpuSortInit(CSInput input)
{
    const uint i=input.DispatchThreadID.x;
    if (i>=_VfxSortParams.x)
        return;
    VfxGpuSortRecord rec=(VfxGpuSortRecord)0;
    rec._slot=0xffffffffu;
    if (i<min(_VfxArgs[1],_VfxTickInfo.x))
    {
        const uint slot=_VfxVisibleIndices[i];
        if (slot<_VfxTickInfo.x)
        {
            const GpuParticleState p=_VfxStateRead[slot];
            float3 center=p._position;
            if (_VfxViewInfo.x>0.5f)
                center=mul(_VfxEmitterToWorld,float4(center,1.0f)).xyz;
            rec._depth=mul(_VfxSortView,float4(center,1.0f)).z;
            rec._serial_hi=p._serial_hi;
            rec._serial_lo=p._serial_lo;
            // Finite particles and valid transforms imply finite depth. Keep a deterministic
            // record for extreme depth overflow rather than deleting a visible instance.
            rec._depth=isfinite(rec._depth)?rec._depth:0.0f;
            rec._slot=slot;
        }
    }
    _VfxSortRecords[i]=rec;
}

bool SortBefore(VfxGpuSortRecord a,VfxGpuSortRecord b)
{
    if (a._slot==0xffffffffu || b._slot==0xffffffffu)
        return b._slot==0xffffffffu && a._slot!=0xffffffffu;
    if (a._depth!=b._depth)
        return _VfxSortParams.w!=0u?a._depth<b._depth:a._depth>b._depth;
    if (a._serial_hi!=b._serial_hi)
        return a._serial_hi<b._serial_hi;
    if (a._serial_lo!=b._serial_lo)
        return a._serial_lo<b._serial_lo;
    return a._slot<b._slot;
}

[numthreads(VFX_GPU_THREADGROUP_WIDTH,1,1)]
void GpuSortBitonic(CSInput input)
{
    const uint i=input.DispatchThreadID.x;
    const uint partner=i^_VfxSortParams.z;
    if (i>=_VfxSortParams.x || partner<=i || partner>=_VfxSortParams.x)
        return;
    const VfxGpuSortRecord a=_VfxSortRecords[i];
    const VfxGpuSortRecord b=_VfxSortRecords[partner];
    const bool forward=(i&_VfxSortParams.y)==0u;
    const bool swap_records=forward?SortBefore(b,a):SortBefore(a,b);
    if (swap_records)
    {
        _VfxSortRecords[i]=b;
        _VfxSortRecords[partner]=a;
    }
}

[numthreads(1,1,1)]
void GpuRendererArgs(CSInput input)
{
    _VfxRendererArgs[0]=_VfxRendererArgInfo.x;
    _VfxRendererArgs[1]=_VfxArgs[1];
    _VfxRendererArgs[2]=_VfxRendererArgInfo.y;
    _VfxRendererArgs[3]=_VfxRendererArgInfo.z;
    _VfxRendererArgs[4]=0u;
}
