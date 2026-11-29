#ifndef OPENMW_MWRENDER_SHADOWCASTERS_H
#define OPENMW_MWRENDER_SHADOWCASTERS_H

namespace MWRender
{
    // What the sun's shadow cascades draw (task 0395). Pure so that the rule is tested without a renderer.
    struct ShadowCasters
    {
        bool mTerrain = false;
        bool mObjects = false;
        bool mActors = false;
        bool mPlayer = false;

        friend bool operator==(const ShadowCasters&, const ShadowCasters&) = default;
    };

    struct ShadowCasterSettings
    {
        bool mTerrain = false;
        bool mObjects = false;
        bool mActors = false;
        bool mPlayer = false;
        bool mEnableIndoor = true; // [Shadows] enable indoor shadows
    };

    // OpenMW's rule: an interior casts only when `enable indoor shadows` is on, and then only terrain, actors and the
    // player (the objects of a Morrowind interior are not drawn into the cascades: "limitations with Morrowind's
    // data"). OpenEden (task 0395): a neutral interior whose own key light is on (`neutralInteriorSun`, set only for a
    // Skyrim cell and only with `[Shadows] neutral interior sun shadows`) casts like an exterior, objects included,
    // whatever `enable indoor shadows` says: its light is a real directional light and its furniture is made to shade.
    inline ShadowCasters chooseShadowCasters(
        const ShadowCasterSettings& settings, bool exterior, bool neutralInteriorSun)
    {
        if (!exterior && !settings.mEnableIndoor && !neutralInteriorSun)
            return {};
        ShadowCasters casters;
        casters.mTerrain = settings.mTerrain;
        casters.mObjects = settings.mObjects && (exterior || neutralInteriorSun);
        casters.mActors = settings.mActors;
        casters.mPlayer = settings.mPlayer;
        return casters;
    }
}

#endif
