// The object shader's vertex stage, in Slang (task 0072, stage f): the twin of default/main.vert. It must declare what
// the GLSL declares with the same defines (checked by SlangPermutations); the define sets with a file are listed in
// default/main.vert.sets. A set with TEXCOORD or PARTICLE names its count of texture coordinate sets (UVSETS_<n>,
// lib/uvsets.slang), which the GLSL takes as the specialization constant numUvSets; the pipeline chooses the twin of its
// count. The statements follow the GLSL one for one and its comments give the reasons; change both together. GLSL's
// M * v is mul(M, v) and v * M is mul(v, M); mat3(m) of a mat4 is (float3x3)m; inverse comes from the glsl module.
import glsl;

#ifdef MODE_CONSTANTS
// Task 0363 (stage d, plan M): the constants permutation of the one vertex define that is a setting, the far tree sway
// (lib/objectconstants.slang, Pipeline::objectVertexConstants). The sway's code is compiled in and branches on cLodSway.
import lib.objectconstants;
#define LOD_SWAY
#define IF_BEGIN(c) if (c) {
#define IF_END }
#else
#define IF_BEGIN(c)
#define IF_END
#endif

import lib.pushconstants;
#include "lib/material/bindings.slang"
#include "lib/material/descriptors_vert.slang"
import lib.view.scene;
import lib.view.screencoord;
import lib.light.pointdiffuse;

[[vk::constant_id(START_UVSET_CONSTANTS + TEXMAT_BINDING)]] const int texmatUv = 0;

import lib.attributes;

#ifdef MORPH
[[vk::binding(MORPH_BINDING, TEXTURE_SET)]] StructuredBuffer<float4> morphdata;
[[vk::binding(MORPH_WEIGHTS_BINDING, TEXTURE_SET)]] StructuredBuffer<float> morphweights;
#endif

#ifdef PARTICLE
import lib.particle.data;
[[vk::binding(PARTICLE_BINDING, TEXTURE_SET)]] StructuredBuffer<Particle> particles;
#include "lib/particle/analytic.slang"
#endif

#ifdef BILLBOARD
import lib.math.billboard;
#endif

#ifdef INSTANCE
import lib.groundcover;
#endif
#ifdef INSTANCE_TINT
import lib.groundcoverbend;
import lib.material.grasstransmissionsettings;
#endif

#include "lib/uvsets.slang"
import lib.inout;

struct VertexOutput
{
    CommonInout io;
    float4 position : SV_Position;
};

[shader("vertex")]
VertexOutput vertMain(VertexAttributes input, uint vertexIndexU : SV_VulkanVertexID)
{
    VertexOutput output;
    int vertexIndexI = int(vertexIndexU);
#ifdef MORPH
    float4 vertex = float4(0, 0, 0, 1);
    uint numMorphs = uint(morphdata[0].w);
    for (int i = 0; uint(i) < numMorphs; ++i)
        vertex.xyz += morphweights[i] * morphdata[vertexIndexU * numMorphs + uint(i)].xyz;
#elif defined(PARTICLE)
    Particle particle = particles[vertexIndexI / 6];
    int secondTriangle = vertexIndexI / 3;
    int vertexIndex = (secondTriangle * 3) + ((vertexIndexI + secondTriangle) % 3) * (-secondTriangle * 2 + 1);
    float2 texCoord = float2(float(vertexIndex & 1), float((vertexIndex >> 1) & 1));
    // osgParticle's corners at +- size on each axis (see the GLSL).
    float2 offsetCoord = (texCoord - 0.5) * 2.0;
    float2 particleUv = texCoord;
    if (particle.velocityAge.w < -0.5)
    {
        // Task 0359 stage b: an analytic Skyrim particle (see the GLSL and lib/particle/analytic.slang).
        int sixth = vertexIndexI % 6;
        int corner = sixth == 0 ? 0 : ((sixth == 1 || sixth == 4) ? 1 : ((sixth == 2 || sixth == 3) ? 2 : 3));
        texCoord = float2(float(corner & 1), float((corner >> 1) & 1));
        offsetCoord = (texCoord - 0.5) * 2.0;
        AnalyticParticle ap = analyticParticle(
            particle, particles[0], particles[1], particles[2], particles[3], particles[4], scene.time);
        float spinCos = cos(ap.angle), spinSin = sin(ap.angle);
        offsetCoord = float2(spinCos * offsetCoord.x - spinSin * offsetCoord.y, spinSin * offsetCoord.x + spinCos * offsetCoord.y)
            * float2(ap.aspect, 1.0);
        particleUv = float2(ap.rect.x + texCoord.x * ap.rect.y, ap.rect.z + (1.0 - texCoord.y) * ap.rect.w);
        particle.positionSize = float4(ap.position, ap.size);
        particle.color = ap.color;
        particle.velocityAge.w = ap.age;
        particle.maxAge = float4(ap.life, ap.size, 0.0, 0.0);
    }
    float4 vertex = float4(particle.positionSize.xyz, 1.0);
    float deadFactor = isDead(particle) ? 0 : 1;
    float3 xAxis = mul(float4(1, 0, 0, 0), pc.modelview).xyz;
    float3 yAxis = mul(float4(0, 1, 0, 0), pc.modelview).xyz;
    vertex.xyz
        += (offsetCoord.x * normalize(xAxis) + offsetCoord.y * normalize(yAxis)) * particle.positionSize.w * deadFactor;

    output.io.texCoord[0] = particleUv;
    output.io.color = particle.color * deadFactor;
#ifdef SOFT_PARTICLE
    output.io.softParticleSize = particle.maxAge.y;
#endif
#elif defined(VERTEX)
    float4 vertex = float4(input.inVertex, 1.0);
#endif

#ifdef SKIN
    float4x4 skinMat = input.inBoneWeights.x * boneMatrices[int(input.inBoneIndices.x)]
        + input.inBoneWeights.y * boneMatrices[int(input.inBoneIndices.y)]
        + input.inBoneWeights.z * boneMatrices[int(input.inBoneIndices.z)]
        + input.inBoneWeights.w * boneMatrices[int(input.inBoneIndices.w)];
#ifdef GBUFFER_MOTION
    // The second half of the bone array holds the previous frame's matrices (Anim::Skin::keepPreviousMatrices).
    uint boneArrayLength, boneStride;
    boneMatrices.GetDimensions(boneArrayLength, boneStride);
    uint boneCount = boneArrayLength / 2u;
    float4x4 prevSkinMat = input.inBoneWeights.x * boneMatrices[int(input.inBoneIndices.x) + int(boneCount)]
        + input.inBoneWeights.y * boneMatrices[int(input.inBoneIndices.y) + int(boneCount)]
        + input.inBoneWeights.z * boneMatrices[int(input.inBoneIndices.z) + int(boneCount)]
        + input.inBoneWeights.w * boneMatrices[int(input.inBoneIndices.w) + int(boneCount)];
    float4 prevVertex = mul(prevSkinMat, vertex);
#endif
    vertex = mul(skinMat, vertex);
#ifdef NORMAL
    float3 normal = mul(float4(input.inNormal, 0), inverse(skinMat)).xyz;
#endif
#ifdef NORMAL_MAP
    float3 tangent = mul(float4(input.inTangent.xyz, 0), inverse(skinMat)).xyz;
#endif
#elif defined(NORMAL)
    float3 normal = input.inNormal;
#ifdef NORMAL_MAP
    float3 tangent = input.inTangent.xyz;
#endif
#endif

#ifdef INSTANCE
    // OpenMW's groundcover instance transform: rotate, scale, then offset within the chunk.
    float instanceHeight = vertex.z;
#ifdef INSTANCE_TINT
    float4x4 instanceRotation = groundcoverTiltRotation(input.inInstanceRotation.xy, input.inInstanceRotation.z);
#else
    float4x4 instanceRotation = groundcoverRotation(input.inInstanceRotation);
#endif
    vertex = float4(mul(instanceRotation, float4(vertex.xyz * input.inInstanceOffset.w, 1.0)).xyz
            + input.inInstanceOffset.xyz,
        1.0);
#ifdef NORMAL
    normal = mul((float3x3)instanceRotation, normal);
#endif
#ifdef NORMAL_MAP
    tangent = mul((float3x3)instanceRotation, tangent);
#endif
#ifdef INSTANCE_TINT
    // Task 0390: `[Rendering] grass lighting` marks a tuft by the SIGN of its sway speed (a negative one is lit): the
    // light sees the ground's normal with a little of the card's, as the ground under the tuft is lit.
    bool grassLit = input.inInstanceTint.w < 0.0;
#ifdef NORMAL
    if (grassLit)
    {
        float2 grassTilt = input.inInstanceRotation.xy;
        float3 grassGround = float3(grassTilt, sqrt(max(0.0, 1.0 - dot(grassTilt, grassTilt))));
        normal = grassLightNormal(grassGround, normal);
    }
#endif
#endif
#endif

#ifdef BILLBOARD
    float4 viewPos = mul(billboardModelView(pc.modelview), vertex);
#else
    float4 viewPos = mul(pc.modelview, vertex);
#endif

#ifdef INSTANCE
    // Wind and stomping move the vertex in the world's XY plane; beyond the fade-out distance the instance is dropped.
    float3 worldPos = mul(scene.invView, viewPos).xyz;
#ifdef INSTANCE_TINT
    float groundcoverTime = scene.time * input.inInstanceTint.w * (grassLit ? -1.0 : 1.0); // the grass record's wave period
#else
    float groundcoverTime = scene.time;
#endif
    float2 displacement = groundcoverDisplacement(worldPos, instanceHeight, groundcoverTime, scene.groundcoverPlayer.xyz,
        scene.groundcoverPlayer.w, int(scene.groundcoverParams.y), int(scene.groundcoverParams.z));
    viewPos.xyz += mul(transpose((float3x3)scene.invView), float3(displacement, 0.0));
#ifdef INSTANCE_TINT
    {
        // Task 0399: the neutral grass bends away from the nearest actors (`[Rendering] grass collision`; a count of 0 in
        // the buffer, its stand-in and the setting off, bends nothing). The tuft's root is the vertex's place less its height.
        float bendHeight = instanceHeight * input.inInstanceOffset.w;
        float3 bend = grassBendDisplacement(float3(worldPos.xy, worldPos.z - bendHeight), bendHeight);
        viewPos.xyz += mul(transpose((float3x3)scene.invView), bend);
    }
#endif
#endif

#if defined(LOD_SWAY) && defined(COLOR)
    IF_BEGIN(cLodSway)
    {
        // See the GLSL (needs COLOR). The GLSL's texmat[0] (first column) is texmat[r][0] for r = 0..2 here.
        float3 swayWorld = mul(scene.invView, viewPos).xyz;
        float4 swayParams = float4(texMat.texmat[0][0], texMat.texmat[1][0], texMat.texmat[2][0], texMat.texmat[3][0]);
        float swayAngle = swayParams.z + 0.00041 * swayWorld.x + 0.00033 * swayWorld.y;
        float swayWave = 0.5 + 0.35 * sin(swayAngle) + 0.15 * sin(3.0 * swayAngle + 1.3);
        float2 swayWind = swayParams.xy;
        float2 swayPush = swayWind * swayWave + float2(-swayWind.y, swayWind.x) * (0.25 * cos(swayAngle));
        // texmat[0].w is the distance boost's reference (0: none); see the GLSL.
        float swayBoostReference = texMat.texmat[3][0];
        if (swayBoostReference > 0.0)
            swayPush *= clamp(length(viewPos.xyz) / swayBoostReference, 1.0, 6.0);
        viewPos.xyz += mul(transpose((float3x3)scene.invView), float3(swayPush * (input.inColor.a * input.inColor.a), 0.0));
    }
    IF_END
#endif

    output.io.viewPos = viewPos.xyz;
    output.position = mul(pc.projection, viewPos);
#ifdef GBUFFER_MOTION
    // The same vertex with the previous frame's bones, through this frame's camera and model.
    float4 prevClip = mul(pc.projection, mul(pc.modelview, prevVertex));
    output.io.motion = (prevClip.w > 0.0 && output.position.w > 0.0)
        ? 0.5 * (output.position.xy / output.position.w - prevClip.xy / prevClip.w)
        : float2(0.0);
#endif
#ifdef INSTANCE
    if (length(mul(pc.modelview, float4(input.inInstanceOffset.xyz, 1.0)).xyz) > scene.groundcoverParams.x)
        output.position = float4(0.0, 0.0, 0.0, 1.0);
#endif

#ifdef TEXCOORD
    for (int i = 0; i < NUM_UV_SETS; ++i)
        output.io.texCoord[i] = input.inTexCoord[i];
#endif
#ifdef TEXMAT
    output.io.texCoord[texmatUv] = mul(texMat.texmat, float4(output.io.texCoord[texmatUv], 0.0, 1.0)).xy;
#endif
#ifdef NORMAL
    float3 viewNormal = mul(float4(normal, 0), inverse(pc.modelview)).xyz;
    output.io.viewNormal = viewNormal;
#ifdef NORMAL_MAP
    // OpenMW's generateTangentSpace (see the GLSL).
    float3 modelTangent = normalize(tangent);
    float3 binormal = cross(normalize(normal), modelTangent) * input.inTangent.w;
    output.io.viewTangent = mul(float4(modelTangent, 0), inverse(pc.modelview)).xyz;
    output.io.viewBinormal = mul(float4(binormal, 0), inverse(pc.modelview)).xyz;
    output.io.viewNormal = mul(float4(normalize(normal), 0), inverse(pc.modelview)).xyz;
#endif
    float3 viewVec = normalize(viewPos.xyz);
    float3 r = reflect(viewVec, viewNormal);
    float m = 2.0 * length(r + float3(0, 0, 1));
    output.io.envUV = r.xy / m + 0.5;
    output.io.pointLightDiffuse
        = pointLightDiffuse(clipPosToScreenCoord(output.position), normalize(viewNormal), viewPos.xyz);
#endif
#ifdef COLOR
#ifdef MODE_CONSTANTS
    output.io.color = input.inColor;
    if (cLodSway)
        output.io.color = float4(input.inColor.rgb, 1.0); // the alpha byte carried the sway weight
#elif defined(LOD_SWAY)
    output.io.color = float4(input.inColor.rgb, 1.0); // the alpha byte carried the sway weight
#else
    output.io.color = input.inColor;
#endif
#ifdef INSTANCE_TINT
    output.io.color.rgb *= input.inInstanceTint.rgb; // the land colour and the grass record's colour range
    if (grassLit)
    {
        // Task 0390: the sun through the leaf when the tuft is between the eye and the sun, and the tuft's own shade.
        // Task 0413: with `grass transmission` the glow is made per pixel by the fragment stage (it knows the sun's
        // shadow, this stage does not), so the vertex glow is 0 here; the shade stays.
        float sunStrength = dot(scene.lightDiffuse.xyz, float3(0.2126, 0.7152, 0.0722));
        float glow = grassTransmission(normalize(viewPos.xyz), normalize(scene.lightViewPos.xyz), sunStrength);
        if (cGrassTransmission > 0.0)
            glow = 0.0;
        float shade = grassBaseShade(instanceHeight * input.inInstanceOffset.w);
        output.io.color.rgb *= (1.0 + glow) * shade;
    }
#endif
#endif
    return output;
}
