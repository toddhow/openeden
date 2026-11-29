#ifndef OPENEDEN_GAME_SKYRIMSE_RECORDS_H
#define OPENEDEN_GAME_SKYRIMSE_RECORDS_H

// A game-neutral, engine-type-free MODEL of Skyrim SE records (task 0086, "record loading", first slice). It is built
// from the raw records of Content::Plugin (components/contentsource) and holds plain structs only: no ESMStore, no
// MWWorld, no renderer type, no Jolt/Qt/OSG type. Nothing here is wired into the engine; which world model the
// engine would load these into is an open question (task 0086 stage log).
//
// Hostile input: every size read from a file is checked against the bytes that remain before it is used, every list
// and string is capped (ParseLimits), nothing throws, and a bad record becomes a located Content::Error while the walk
// goes on with the next record. The same plugin parsed twice gives the same ParsedPlugin.
//
// Layouts are from recall of the UESP / TES5Edit documentation and a cross-reading of the cc9cii readers in
// components/esm4 (loadcell.cpp, loadrefr.cpp, loadnpc.cpp, loadarmo.cpp, loadlvli.cpp ...), which are stream-based and
// throw, so they are not called here. Each layout detail is marked in records.cpp as VERIFIED (checked against the
// installed plugins by tools/skyrimse_records_check) or RECALLED-VERIFY (not checked).

#include <game_skyrimse/vmad.hpp>

#include <components/contentsource/plugin.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace game_skyrimse
{
    /// A form id in the load order's namespace: the plugin index in the top byte (0x00 to 0xFD), or 0xFE, a light
    /// plugin's index in the next 12 bits and the record's 12 bit id in the low 12 bits. 0 is "no form".
    using FormId = std::uint32_t;
    inline constexpr FormId kNullFormId = 0;
    /// A reference to a plugin the load order does not hold. Not a legal id (0xFFFFFFFF would be plugin 0xFF).
    inline constexpr FormId kUnresolvedFormId = 0xFFFFFFFFu;

    struct Vec3
    {
        float x = 0;
        float y = 0;
        float z = 0;
    };

    // ---- load order and form id resolution -----------------------------------------------------------------------

    /// The plugins of a session in load order. Normal plugins take indices 0 to 253 (0xFD), light plugins (ESL flag)
    /// take their own index of 0 to 4095 (the "FE xxx" space). Names compare case-insensitively.
    class LoadOrder
    {
    public:
        static constexpr std::size_t kMaxNormal = 254;
        static constexpr std::size_t kMaxLight = 4096;

        /// False with `error` when the plugin is a duplicate or its space is full.
        [[nodiscard]] bool add(std::string name, bool light, std::string& error);
        [[nodiscard]] bool contains(std::string_view name) const;
        /// The id prefix of a plugin's records: (index << 24), or 0xFE000000 | (light index << 12).
        [[nodiscard]] std::optional<FormId> prefixOf(std::string_view name) const;
        [[nodiscard]] bool isLight(std::string_view name) const;
        /// The lower-case name of the plugin that owns a load-order form id (task 0125: facegen files are named by it);
        /// nullopt when no plugin of this load order has that prefix.
        [[nodiscard]] std::optional<std::string> nameOfId(FormId id) const;
        [[nodiscard]] std::size_t normalCount() const { return mNormal; }
        [[nodiscard]] std::size_t lightCount() const { return mLight; }

    private:
        struct Entry
        {
            FormId mPrefix = 0;
            bool mLight = false;
        };
        std::map<std::string, Entry> mEntries; // lower-cased name
        std::size_t mNormal = 0;
        std::size_t mLight = 0;
    };

    /// Turns the form ids stored in one plugin into load order ids. The top byte of a stored id indexes the plugin's
    /// master list; a value at or past the list's size means the plugin itself.
    class FormIdResolver
    {
    public:
        /// `selfName` must be in `order` for ids of the plugin itself to resolve.
        FormIdResolver(const Content::Header& header, std::string selfName, const LoadOrder& order);

        /// 0 stays 0. Nullopt when the plugin the id points into is not in the load order.
        [[nodiscard]] std::optional<FormId> resolve(std::uint32_t stored) const;

        /// The inverse for this plugin's own records (task 0143): the id as THIS plugin stores a record it made,
        /// (its master count << 24) | the low 24 bits. Nullopt when the load order id is not one of this plugin's own
        /// records, and for a light plugin (not needed yet).
        [[nodiscard]] std::optional<std::uint32_t> ownStoredId(FormId id) const;

    private:
        std::vector<std::optional<FormId>> mMasterPrefixes; // by master index; nullopt: not in the load order
        std::vector<bool> mMasterLight;
        std::optional<FormId> mSelfPrefix;
        bool mSelfLight = false;
    };

    // ---- strings -------------------------------------------------------------------------------------------------

    /// A name field. In a localised plugin the record holds a 4 byte id into the plugin's string tables and `text`
    /// stays empty until the id is looked up (StringTable); otherwise `text` is the zero-terminated string stored.
    struct LString
    {
        bool mPresent = false;
        bool mLocalized = false;
        std::uint32_t mId = 0;
        std::string mText;
    };

    enum class StringTableKind
    {
        Strings, ///< .STRINGS: names (FULL), zero-terminated entries
        DlStrings, ///< .DLSTRINGS: descriptions, length-prefixed entries
        IlStrings, ///< .ILSTRINGS: dialogue lines, length-prefixed entries
    };

    /// One of a localised plugin's string tables, parsed from the file's bytes. Strings are Windows-1252 bytes as
    /// stored (not converted).
    class StringTable
    {
    public:
        /// False with `error` filled for a table that is cut short, whose directory points outside its data, or that
        /// asks for more than the caps allow. `name` is what errors call the file.
        [[nodiscard]] static bool parse(std::span<const std::byte> bytes, StringTableKind kind, const std::string& name,
            StringTable& out, Content::Error& error);

        [[nodiscard]] const std::string* find(std::uint32_t id) const;
        [[nodiscard]] std::size_t size() const { return mStrings.size(); }

    private:
        std::map<std::uint32_t, std::string> mStrings;
    };

    /// "strings\<plugin base name>_<language>.<ext>", lower case, with backslashes as the archives name files.
    [[nodiscard]] std::string stringTablePath(
        std::string_view pluginName, std::string_view language, StringTableKind kind);

    /// Fills `text` of a localised, present name from the table (false: not localised, not present, or id unknown).
    [[nodiscard]] bool lookupLString(LString& value, const StringTable& table);

    // ---- records -------------------------------------------------------------------------------------------------

    namespace RecordFlags
    {
        /// Header flags of a record (UESP). 0x20, 0x400 and 0x800 are consistent with the data (see the check tool);
        /// all five values are confirmed by upstream components/esm4/common.hpp RecordFlag (Rec_Deleted,
        /// Rec_Persistent, Rec_Disabled, Rec_Ignored, Rec_VisDistant) at 97722d48f9, itself from UESP.
        inline constexpr std::uint32_t Deleted = 0x20;
        inline constexpr std::uint32_t Persistent = 0x400;
        inline constexpr std::uint32_t InitiallyDisabled = 0x800;
        inline constexpr std::uint32_t Ignored = 0x1000;
        inline constexpr std::uint32_t VisibleWhenDistant = 0x8000;
    }

    /// What every record has.
    struct RecordCommon
    {
        FormId mId = kNullFormId;
        std::uint32_t mStoredId = 0; ///< as stored in the file
        std::uint32_t mFlags = 0; ///< the record header's flags
        std::string mEditorId;
        std::uint64_t mOffset = 0; ///< in the file, for messages

        [[nodiscard]] bool deleted() const { return (mFlags & RecordFlags::Deleted) != 0; }
    };

    struct WorldRecord
    {
        RecordCommon mCommon;
        LString mName;
        FormId mParent = kNullFormId; ///< the parent worldspace (WNAM), if any
    };

    enum class RefKind
    {
        Placed, ///< REFR
        Actor, ///< ACHR
    };

    /// Which child group of its cell a placed reference was in.
    enum class RefGroup
    {
        Persistent, ///< group type 8
        Temporary, ///< group type 9
        VisibleDistant, ///< group type 10
        Other, ///< outside the three (a damaged file)
    };

    struct EnableParent
    {
        FormId mParent = kNullFormId;
        std::uint8_t mFlags = 0; ///< bit 0: opposite of the parent's state; bit 1: pop in (confirmed by upstream
                                 ///< components/esm4/reference.hpp EnableParent at 97722d48f9, itself from UESP)
    };

    /// XOWN and XRNK: who owns a placed reference. XOWN is one form id (an NPC_ or a FACT); XRNK is the faction rank
    /// that is needed to use it freely and only follows an XOWN of a faction. VERIFIED on the installed plugins
    /// (tools/skyrimse_records_check): XOWN is always 4 bytes, XRNK always 4 bytes (an int32) and only after an XOWN.
    /// XGLB (an owner's global) does not occur on Skyrim SE references and is not decoded.
    struct RefOwner
    {
        FormId mOwner = kNullFormId; ///< resolved; kUnresolvedFormId when the owner's plugin is not in the load order
        std::optional<std::int32_t> mRank; ///< XRNK, if present
    };

    /// XLOC: the lock of a door or container reference. VERIFIED size 20 on the installed plugins (535 plugins): level
    /// (u8) at 0, three padding bytes (they hold garbage and are NOT read), the key (a form id) at 4, flags (u8) at 8
    /// (0 or 4 in the installed data; 4 is "leveled lock" in the UESP documentation, RECALLED-VERIFY), three padding
    /// bytes (garbage, not read) and eight bytes at 12 that are zero in every installed record (not read). Upstream's
    /// ESM4 reader agrees on the level and key positions and does not establish the flag bytes
    /// (docs/research/0051-upstream-esm-audit.md).
    struct RefLock
    {
        std::uint8_t mLevel = 0; ///< 1, 25, 50, 75, 100 or 255 ("requires key") in the installed data; also 0
        FormId mKey = kNullFormId; ///< resolved, 0 for none
        std::uint8_t mFlags = 0;
    };

    /// XTEL: where a door leads. VERIFIED size 32: the destination door reference (a form id of a REFR in the other
    /// cell), the arrival position and rotation (six f32, radians for the rotation) and a flags word (0 or 1 in the
    /// installed data; bit 0 is "no alarm" in the UESP documentation and upstream's reader, RECALLED-VERIFY).
    struct RefTeleport
    {
        FormId mDoor = kNullFormId; ///< resolved; kUnresolvedFormId when its plugin is not in the load order
        Vec3 mPosition;
        Vec3 mRotation;
        std::uint32_t mFlags = 0;
    };

    /// XLKR: a linked reference (task 0135 stage S6f). VERIFIED on the five masters (Python walk, aggregates): 8 bytes,
    /// a keyword form id (null in all 863,173 placements scanned that patrol packages reach: the unkeyworded link is
    /// the patrol chain) and the linked reference. 14 subrecords of 4 bytes exist and decode to nothing.
    struct RefLink
    {
        FormId mKeyword = kNullFormId; ///< resolved; kNullFormId for the unkeyworded link
        FormId mRef = kNullFormId; ///< resolved; kUnresolvedFormId when its plugin is not in the load order
    };

    /// The most links kept for one placement.
    inline constexpr std::size_t kMaxRefLinks = 16;

    /// REFR XPRM (task 0256): the primitive of a trigger volume. VERIFIED size 32: three floats of bounds, three of
    /// colour, one float, then a u32 type (2 = sphere in every word wall trigger of the five masters).
    struct RefPrimitive
    {
        float mBounds[3] = {};
        std::uint32_t mType = 0;
    };

    struct PlacedRef
    {
        RefKind mKind = RefKind::Placed;
        RefGroup mGroup = RefGroup::Other;
        RecordCommon mCommon;
        FormId mBase = kNullFormId; ///< NAME
        bool mHasTransform = false;
        Vec3 mPosition;
        Vec3 mRotation; ///< radians, as stored
        float mScale = 1.0f; ///< XSCL
        std::optional<EnableParent> mEnableParent; ///< XESP
        std::optional<RefOwner> mOwner; ///< XOWN (+ XRNK)
        std::optional<RefLock> mLock; ///< XLOC
        std::int32_t mItemCount = 0; ///< XCNT (task 0208): the count of a placed stack, 0 when none
        std::optional<RefTeleport> mTeleport; ///< XTEL
        std::vector<RefLink> mLinks; ///< XLKR (stage S6f), file order
        /// XPRD (stage S6f): the seconds a patrolling actor idles at this marker. VERIFIED size 4 (a float: 10.0, 3.0,
        /// 6.0 in the data) on 4,340 placements; negative means none.
        float mPatrolIdle = -1.f;
        /// VMAD (task 0176): the scripts the placement carries, form ids resolved to load order ids (0 when
        /// unresolved).
        std::vector<vmad::Script> mScripts;
        /// XPRM (task 0256): set when the placement is a primitive volume.
        std::optional<RefPrimitive> mPrimitive;
        /// XRDS (task 0355 stage i): 4 bytes, the radius delta of a light reference (VERIFIED size 4 on 14,072
        /// placements of the five masters; also on 401 placements whose base is no light: they are ignored).
        std::optional<float> mLightRadiusDelta;
        /// XLIG (task 0355 stage i): 16 bytes (10,102) or 20 (2,438) on light references: FOV, fade offset, end
        /// distance cap, shadow depth bias (RECALLED-VERIFY names; the data agrees for the fade offset: a delta). Only
        /// the fade offset is read.
        std::optional<float> mLightFadeDelta;
        /// XEMI (task 0376 stage d): 4 bytes, the REGN or LIGH whose colour lights the placement's External_Emittance
        /// shapes (a town's window light region). 0 when absent or unresolved.
        FormId mEmittance = 0;

        [[nodiscard]] bool persistent() const { return (mCommon.mFlags & RecordFlags::Persistent) != 0; }
        [[nodiscard]] bool initiallyDisabled() const { return (mCommon.mFlags & RecordFlags::InitiallyDisabled) != 0; }
    };

    namespace CellFlags
    {
        inline constexpr std::uint16_t Interior = 0x0001;
        inline constexpr std::uint16_t HasWater = 0x0002;
        inline constexpr std::uint16_t CantTravelFromHere = 0x0004;
        inline constexpr std::uint16_t NoLodWater = 0x0008;
        inline constexpr std::uint16_t PublicArea = 0x0020;
        inline constexpr std::uint16_t HandChanged = 0x0040;
        inline constexpr std::uint16_t ShowSky = 0x0080;
        inline constexpr std::uint16_t UseSkyLighting = 0x0100;
    }

    struct CellGrid
    {
        std::int32_t x = 0;
        std::int32_t y = 0;
    };

    /// The first 20 bytes of XCLL: ambient colour (R G B A), directional colour, fog near colour, fog near distance
    /// f32, fog far distance f32. Layout checked against the Whiterun inn's values (a dim warm ambient, fog 512 to
    /// 2000); the rest of the record (directional rotation, fade, fog clip and power, the ambient cube, specular,
    /// fresnel, far fog colour and maximum, light fade, inherit flags) is not decoded.
    struct CellLightingData
    {
        std::array<std::uint8_t, 3> mAmbient{};
        std::array<std::uint8_t, 3> mDirectional{};
        std::array<std::uint8_t, 3> mFogColor{};
        float mFogNear = 0.0f;
        float mFogFar = 0.0f;
        /// Task 0303: the inherit flags of a 92 byte XCLL (offset 88): the values a cell takes from its lighting
        /// template (LTMP, a LGTM record) instead of its own. 0 for a 64 byte XCLL and for a LGTM record itself.
        std::uint32_t mInherit = 0;
        /// Task 0355 (follow-up): the fog curve. XCLL offset 36 (fog power) and, in a 92 byte XCLL, offset 76 (fog
        /// max). Field order from xEdit's `wbCELL` XCLL (RECALLED-VERIFY); the data agrees: over the five masters'
        /// 969 lighting records power is 1.0 in 625, 0.4 to 0.9 in 331, 1.5 to 2.5 in 5, and max is 1.0 in 786, 0.2
        /// to 0.9 in 147, 0.0 in 22 and wild numbers (6000, 8, 13000) in 4. 1 = the plain linear fog.
        float mFogPower = 1.0f;
        float mFogMax = 1.0f;
        /// Task 0362 item 1: the fog FAR colour (92 byte XCLL offset 72; an LGTM record's DATA the same). Over the five
        /// masters it differs from the near colour in 222 of 928 interiors' own data and in 95 of 125 lighting
        /// templates. mHasFogFar is false for a 64 byte XCLL.
        std::array<std::uint8_t, 3> mFogFarColor{};
        bool mHasFogFar = false;
        /// Task 0355 stage e: the ambient cube, +X, -X, +Y, -Y, +Z, -Z (XCLL bytes 40 to 63, both sizes; a lighting
        /// template's DALC). Field order RECALLED-VERIFY (xEdit); the data agrees (up is the darkest face, down the
        /// brightest and warmest, as a floor bounce lights a room). mHasCube is false when no record gave one.
        std::array<std::array<std::uint8_t, 3>, 6> mCube{};
        bool mHasCube = false;
        /// Task 0355 stages f and j (xEdit's XCLL layout, RECALLED-VERIFY; the value ranges agree with it): the
        /// directional light's rotation XY and Z in degrees (offsets 20 and 24), its fade (28), the clip distance (32)
        /// and the light fade begin and end (80 and 84, only in a 92 byte record). An LGTM record has the same words.
        std::int32_t mRotationXY = 0;
        std::int32_t mRotationZ = 0;
        float mDirectionalFade = 0.0f;
        float mClipDistance = 0.0f;
        float mLightFadeBegin = 0.0f;
        float mLightFadeEnd = 0.0f;
    };

    /// Task 0303: the XCLL inherit flag bits that matter to the neutral world's interior lighting. Order and meaning
    /// from xEdit's `wbCELL` XCLL definition (Ambient Color, Directional Color, Fog Color, Fog Near, Fog Far, ...):
    /// RECALLED-VERIFY; the data agrees (Dawnguard HQ stores a bright green ambient and sets the Ambient bit).
    namespace LightingInherit
    {
        inline constexpr std::uint32_t Ambient = 0x1;
        inline constexpr std::uint32_t Directional = 0x2;
        inline constexpr std::uint32_t FogColor = 0x4;
        inline constexpr std::uint32_t FogNear = 0x8;
        inline constexpr std::uint32_t FogFar = 0x10;
        /// Task 0355 (follow-up): bits 8 and 9 in xEdit's order (rotation 5, fade 6, clip distance 7, power 8, max 9).
        inline constexpr std::uint32_t FogPower = 0x100;
        inline constexpr std::uint32_t FogMax = 0x200;
        // Task 0355 stages f and j: bits 5, 6, 7 and 10 (the ones the data's template values show: see the task doc).
        inline constexpr std::uint32_t Rotation = 0x20;
        inline constexpr std::uint32_t DirectionalFade = 0x40;
        inline constexpr std::uint32_t ClipDistance = 0x80;
        inline constexpr std::uint32_t LightFade = 0x400;
    }

    /// Task 0291 (follow-up): what the content of an interior cell says about whether a water plane at the cell's XCLW
    /// height can be real. Skyrim.esm has 71 interior cells with the water flag and an XCLW of exactly 0.0 (and none
    /// with another real height); the flag and the number alone cannot tell the cells whose water is at 0 from the many
    /// (Labyrinthian, Mzulft, Embershard Mine, Lost Prospect Mine ...) whose content hangs far above or below 0, where
    /// a plane at 0 floods the entrance or lies under everything.
    struct InteriorWaterEvidence
    {
        bool mAnyObject = false;
        float mMinObjectZ = 0.f; ///< the lowest placed reference of the cell
        bool mAnyDoor = false;
        float mMinDoorZ = 0.f; ///< the lowest teleport door of the cell (its entrances)
        std::uint32_t mCount = 0; ///< task 0330: how many references were counted (0: the bulk rule is not applied)
        float mLowQuarterZ = 0.f; ///< the height under which a quarter of those references lie
    };

    /// An entrance may be wet up to about one standing actor's height (a Ratway door stands 125 units under 0.0); a
    /// plane that floods an entrance deeper than that is not believed. Ours, tuned on the 71 cells (see the task log).
    inline constexpr float kEntranceWetMargin = 128.f;

    /// Task 0330: Dimhollow Crypt's two cells have the flag and an XCLW of 0.0, their entrance stands at 0 and 42
    /// percent of the second cell's content hangs more than 300 units under 0 (the puzzle room is at -1000): a plane
    /// there would drown the player (3 health a second). A plane that lies more than this over the height under which a
    /// QUARTER of the cell's placed content lies is not believed (the Ratway's canal is shallow). Ours, tuned on these
    /// two cells and the Ratway.
    inline constexpr float kMaxQuarterSubmersion = 300.f;

    /// True when the plane at `level` can be real: some of the cell's content lies under it, and no entrance is flooded
    /// deeper than kEntranceWetMargin. A cell with no placed content is not believed.
    [[nodiscard]] bool interiorWaterPlausible(float level, const InteriorWaterEvidence& evidence);

    struct CellRecord
    {
        RecordCommon mCommon;
        LString mName;
        std::uint16_t mFlags = 0; ///< DATA, one or two bytes
        std::optional<CellGrid> mGrid; ///< XCLC, exterior cells
        std::optional<float> mWaterHeight; ///< XCLW
        FormId mLocation = kNullFormId; ///< XLCN
        /// XOWN (task 0213): who owns the cell, 0 when it has no owner. 4 bytes in all 230 of the master's.
        FormId mOwner = kNullFormId;
        /// XCLL, the interior lighting (64 or 92 bytes, VERIFIED on the five masters: 2,360 of 2,360). Only the part
        /// both sizes share is decoded.
        std::optional<CellLightingData> mLighting;
        /// LTMP (task 0303): the lighting template (a LGTM record) the cell inherits from; 0 when it has none.
        FormId mLightingTemplate = kNullFormId;
        /// The world whose children group held the cell, or 0 for an interior cell.
        FormId mWorld = kNullFormId;
        /// Interior cells: the labels of the block (type 2) and sub-block (type 3) groups, otherwise -1.
        std::int64_t mInteriorBlock = -1;
        std::int64_t mInteriorSubBlock = -1;
        /// Exterior cells: the raw labels of the block (type 4) and sub-block (type 5) groups, otherwise 0. VERIFIED on
        /// the installed plugins: a label is (x << 16 | y & 0xFFFF) of the block (grid / 32) or sub-block (grid / 8).
        std::uint32_t mExteriorBlockLabel = 0;
        std::uint32_t mExteriorSubBlockLabel = 0;
        /// An exterior cell that sits directly in its world's children group (the persistent cell of the world).
        bool mWorldPersistentCell = false;
        std::vector<PlacedRef> mPersistent;
        std::vector<PlacedRef> mTemporary;
        std::vector<PlacedRef> mVisibleDistant;
        std::vector<PlacedRef> mOther;
        /// Where the cell sits in its file, so that its references can be read later without walking the whole plugin
        /// (world store, lazy cells): the cell record's offset is mCommon.mOffset; this is the record's size with its
        /// header, and the offset and size (header included) of the cell-children group (type 6) that follows it.
        std::uint64_t mRecordSize = 0;
        bool mHasChildren = false;
        std::uint64_t mChildrenOffset = 0;
        std::uint64_t mChildrenSize = 0;

        [[nodiscard]] bool interior() const { return (mFlags & CellFlags::Interior) != 0; }
        /// Task 0291: the water height of an INTERIOR cell, or nothing. The rule (measured on Skyrim.esm: 590 interior
        /// cells carry an XCLW; 175 have the cell flag 0x0002 and of those 71 a real height, 0.0, the rest the
        /// -2^31 "unset" sentinel; 415 without the flag have 0.0 or the sentinel and are dry): the flag is set AND the
        /// height is a usable number. The flag's name ("has water") is RECALLED-VERIFY, the counts are measured.
        [[nodiscard]] std::optional<float> interiorWaterHeight() const;
        [[nodiscard]] std::size_t refCount() const
        {
            return mPersistent.size() + mTemporary.size() + mVisibleDistant.size() + mOther.size();
        }
    };

    namespace LightFlags
    {
        /// LIGH DATA flag bits. The values below 0x200 agree with the CK documentation, upstream's ESM4 loader
        /// (97722d48f9, a second reader) and the installed masters. **Task 0355 stage g corrected the four bits above
        /// 0x200**, which stage a had shifted by one place: Mutagen's Skyrim schema (read through houseCARL) names
        /// SpotLight 0x200, ShadowSpotlight 0x400, ShadowHemisphere 0x800, ShadowOmnidirectional 0x1000 and
        /// PortalStrict 0x2000 (a portal culling hint, NOT a shadow type), and the editor ids of the records agree:
        /// DefaultTorch01 (omni, 0x1000), DefaultTorch01HalfOmni (0x800), DefaultTorch01Spot (0x400), every Sunlight
        /// shaft a 0x400 spot, and 0x2000 on records of every kind. 0x200 occurs in none of the five masters (a spot
        /// always carries the 0x400 shadow-spotlight bit), so both bits mean a spot cone here.
        inline constexpr std::uint32_t Dynamic = 0x001;
        inline constexpr std::uint32_t Carryable = 0x002;
        inline constexpr std::uint32_t Negative = 0x004;
        inline constexpr std::uint32_t Flicker = 0x008;
        inline constexpr std::uint32_t OffByDefault = 0x020;
        inline constexpr std::uint32_t FlickerSlow = 0x040;
        inline constexpr std::uint32_t Pulse = 0x080;
        inline constexpr std::uint32_t PulseSlow = 0x100;
        inline constexpr std::uint32_t SpotLight = 0x200;
        inline constexpr std::uint32_t SpotShadow = 0x400;
        inline constexpr std::uint32_t HemisphereShadow = 0x800;
        inline constexpr std::uint32_t OmnidirectionalShadow = 0x1000;
        inline constexpr std::uint32_t PortalStrict = 0x2000;
    }

    /// LIGH DATA (48 bytes, VERIFIED on the five masters: 1,740 of 1,740) and FNAM (4 bytes, 1,740 of 1,740). Layout:
    /// time i32, radius u32, colour R G B A (bytes), flags u32, falloff exponent f32, FOV f32, near clip f32, flicker
    /// period f32, flicker intensity amplitude f32, flicker movement amplitude f32, value u32, weight f32.
    struct LightData
    {
        std::int32_t mTime = 0; ///< Duration; negative (no burn-out) on nearly every light of the masters
        std::uint32_t mRadius = 0;
        std::array<std::uint8_t, 4> mColor{ 255, 255, 255, 0 }; ///< R G B A
        std::uint32_t mFlags = 0;
        float mFalloff = 1.0f;
        float mFov = 90.0f;
        float mNearClip = 0.0f;
        float mFlickerPeriod = 0.0f;
        float mFlickerIntensity = 0.0f;
        float mFlickerMovement = 0.0f;
        std::uint32_t mValue = 0;
        float mWeight = 0.0f;
        float mFade = 1.0f; ///< FNAM; 1 when the record has none
        bool mHasFade = false;
    };

    struct StaticRecord
    {
        RecordCommon mCommon;
        std::optional<std::array<std::int16_t, 6>> mBounds; ///< OBND: x1 y1 z1 x2 y2 z2
        std::string mModel; ///< MODL
        /// DNAM of a STAT (task 0460): the maximum angle of its directional material (degrees) and the MATO that is
        /// projected onto it. VERIFIED on the five masters: 8 bytes (11,718 records) or 12 (385), a float then a form
        /// id; the form id is 0 for 9,605 of the 12,103. Meaning of the float: xEdit's "Max Angle (30-120)",
        /// RECALLED-VERIFY.
        float mDirectionalMaxAngle = 90.f;
        FormId mDirectionalMaterial = 0;
    };

    /// DATA of a MATO record (task 0460), 52 bytes: falloff scale, falloff bias, noise UV scale, material UV scale,
    /// projection vector (3 floats), normal dampener, single pass colour (3 floats), single pass (u32), flags (u32).
    /// The size is VERIFIED on the five masters (42 records, 0 odd); the field order is xEdit's wbMATO,
    /// RECALLED-VERIFY, and fits the data (the vector has length 1, the colour channels lie in 0 to 1).
    struct DirectionalMaterialData
    {
        float mFalloffScale = 1.f;
        float mFalloffBias = 0.f;
        float mProjection[3] = { 0.f, 0.f, -1.f };
        float mColour[3] = { 0.f, 0.f, 0.f };
    };

    /// A base form that is placed in the world: ACTI, CONT, DOOR, FLOR, FURN, LIGH, MSTT, TREE, TACT; the carried
    /// things ALCH, AMMO, APPA, BOOK, INGR, KEYM, SCRL, SLGM; and the markers IDLM, SOUN, ASPC, SPEL, TXST (no model).
    /// The same fields as StaticRecord, plus the type.
    /// Task 0221: the harvest data of a FLOR or TREE record. PFIG (4 bytes: an INGR or an LVLI), PFPC (4 bytes: the
    /// percent chance of the ingredient in spring, summer, fall and winter; VERIFIED size on the five masters, the
    /// season order is the CK's and RECALLED-VERIFY) and, FLOR only, RNAM (the activate text: "Harvest", "Pick",
    /// "Catch"; a localised id when the plugin is localised).
    struct HarvestData
    {
        FormId mIngredient = kNullFormId; ///< resolved; kNullFormId when the record names none
        std::array<std::uint8_t, 4> mChances{};
        bool mHasChances = false; ///< PFPC was present and had 4 bytes
        LString mActivateText;
    };

    /// The most buttons a message keeps (the data has 2 to 4; the game allows 10).
    inline constexpr std::size_t kMaxMessageButtons = 10;

    struct ModelRecord
    {
        std::uint32_t mType = 0; ///< The record's FourCC
        RecordCommon mCommon;
        std::optional<std::array<std::int16_t, 6>> mBounds; ///< OBND
        std::string mModel; ///< MODL
        /// LIGH records only: DATA and FNAM.
        std::optional<LightData> mLight;
        /// FULL: the display name (doors, containers, activators ...). Empty when the record has none; a localised name
        /// is resolved by the view like the other names (task 0150).
        LString mName;
        /// VMAD (task 0181): the scripts of the base form, form ids resolved to load order ids (0 when unresolved).
        /// Every placement of the base carries them.
        std::vector<vmad::Script> mScripts;
        /// KWDA (task 0181): the keywords, resolved.
        std::vector<FormId> mKeywords;
        /// FLOR and TREE records with a PFIG, PFPC or RNAM (task 0221).
        std::optional<HarvestData> mHarvest;
        /// DESC of a MESG record (task 0224: the text of a message box); other types leave it absent.
        LString mDescription;
        /// DATA of a LGTM (lighting template) record, task 0303: the first 20 bytes, as in XCLL.
        std::optional<CellLightingData> mLighting;
        /// ITXT of a MESG (task 0237): the buttons' texts, in order, and DNAM bit 0: a message box (else a corner
        /// text).
        std::vector<LString> mButtons;
        bool mMessageBox = false;
        /// RNAM of an ACTI (task 0224: the activate text override, "Mine" on an ore vein); a FLOR's is in mHarvest.
        LString mActivateText;
        /// VNAM of a TACT (task 0338: the voice type a talking activator speaks with, Azura's altar); 0 for any other
        /// type.
        FormId mVoiceType = 0;
        /// DATA of a MATO (task 0460); absent for every other type.
        std::optional<DirectionalMaterialData> mDirectionalData;
    };

    namespace NpcFlags
    {
        /// ACBS flags (UESP). Confirmed, names and values, by upstream components/esm4/loadnpc.hpp ActorBaseFlagsTes5
        /// at 97722d48f9 (itself from UESP): a second reader, not a measurement of the installed plugins.
        inline constexpr std::uint32_t Female = 0x00000001;
        inline constexpr std::uint32_t Essential = 0x00000002;
        inline constexpr std::uint32_t Respawn = 0x00000008;
        inline constexpr std::uint32_t AutoCalcStats = 0x00000010;
        inline constexpr std::uint32_t Unique = 0x00000020;
        inline constexpr std::uint32_t PlayerLevelMult = 0x00000080;
        inline constexpr std::uint32_t Protected = 0x00000800;
        inline constexpr std::uint32_t Summonable = 0x00004000;
        inline constexpr std::uint32_t Invulnerable = 0x80000000u;
    }

    struct NpcRecord
    {
        RecordCommon mCommon;
        LString mName;
        FormId mRace = kNullFormId; ///< RNAM
        FormId mClass = kNullFormId; ///< CNAM
        bool mHasConfig = false; ///< ACBS present
        std::uint32_t mFlags = 0; ///< ACBS flags
        /// ACBS level: the level, or (with PlayerLevelMult) the multiplier times 1000.
        std::uint16_t mLevel = 0;
        std::uint16_t mCalcMin = 0;
        std::uint16_t mCalcMax = 0;
        /// DNAM: the 18 skill values and the three base attributes (RECALLED-VERIFY).
        bool mHasStats = false;
        std::array<std::uint8_t, 18> mSkills{};
        std::uint16_t mHealth = 0;
        std::uint16_t mMagicka = 0;
        std::uint16_t mStamina = 0;
        /// VMAD (task 0181): the scripts of the base NPC, resolved like PlacedRef::mScripts.
        std::vector<vmad::Script> mScripts;

        [[nodiscard]] bool female() const { return (mFlags & NpcFlags::Female) != 0; }
        [[nodiscard]] bool essential() const { return (mFlags & NpcFlags::Essential) != 0; }
        [[nodiscard]] bool unique() const { return (mFlags & NpcFlags::Unique) != 0; }
        [[nodiscard]] bool isProtected() const { return (mFlags & NpcFlags::Protected) != 0; }
    };

    enum class ItemKind
    {
        Armor, ///< ARMO
        Weapon, ///< WEAP
        Misc, ///< MISC
    };

    /// ARMO, WEAP and MISC, names, models, value, weight and keywords only.
    struct ItemRecord
    {
        ItemKind mKind = ItemKind::Misc;
        RecordCommon mCommon;
        LString mName;
        /// WEAP and MISC: MODL. ARMO: MOD2, the male world model (MODL there lists armature forms instead).
        std::string mModel;
        std::string mFemaleModel; ///< ARMO: MOD4
        std::vector<FormId> mArmatures; ///< ARMO: the MODL entries that are 4 bytes (ARMA forms)
        bool mHasData = false;
        std::int32_t mValue = 0;
        float mWeight = 0.0f;
        std::uint16_t mDamage = 0; ///< WEAP only (DATA is 10 bytes)
        std::vector<FormId> mKeywords; ///< KWDA
        /// VMAD (task 0181): the scripts of the base item, resolved like PlacedRef::mScripts.
        std::vector<vmad::Script> mScripts;
    };

    namespace LeveledFlags
    {
        inline constexpr std::uint8_t CalcFromAllLevelsLessThanPlayer = 0x01;
        inline constexpr std::uint8_t CalcForEachItemInCount = 0x02;
        inline constexpr std::uint8_t UseAll = 0x04;
        inline constexpr std::uint8_t SpecialLoot = 0x08;
    }

    struct LeveledEntry
    {
        std::uint16_t mLevel = 0;
        FormId mReference = kNullFormId;
        std::uint16_t mCount = 0;
    };

    struct LeveledList
    {
        bool mIsNpcList = false; ///< LVLN, else LVLI
        RecordCommon mCommon;
        std::uint8_t mChanceNone = 0; ///< LVLD, percent
        std::uint8_t mFlags = 0; ///< LVLF
        FormId mGlobal = kNullFormId; ///< LVLG, the global that replaces the chance
        std::vector<LeveledEntry> mEntries; ///< LVLO
    };

    // ---- the parse -----------------------------------------------------------------------------------------------

    /// Bounds on what a file may make the parse allocate.
    struct ParseLimits
    {
        /// One record's inflated bytes (a record over this is refused with an error).
        std::uint64_t mMaxRecordBytes = 16ull * 1024 * 1024;
        std::uint32_t mMaxEntriesPerList = 4096; ///< leveled entries, keywords, armatures
        std::uint32_t mMaxStringBytes = 64 * 1024; ///< one zstring or file path
        /// Errors kept in ParsedPlugin::mErrors; further ones are only counted.
        std::uint32_t mMaxErrors = 256;
        /// Records kept per type. A plugin has 2^24 form ids at most, but a hostile one can repeat records.
        std::uint64_t mMaxRecordsPerType = 4ull * 1024 * 1024;
        /// Walk the groups and count REFR and ACHR but do not decode them (the world store's index pass; cells are
        /// still decoded, with their children group's place in the file).
        bool mSkipReferences = false;
    };

    /// Per record type: what the walk saw and what became a struct.
    struct TypeCount
    {
        std::uint64_t mSeen = 0;
        std::uint64_t mParsed = 0;
        std::uint64_t mFailed = 0;
        std::uint64_t mDeleted = 0;
    };

    struct ParsedPlugin
    {
        std::string mName;
        Content::Header mHeader;
        std::vector<WorldRecord> mWorlds;
        std::vector<CellRecord> mCells;
        std::vector<StaticRecord> mStatics;
        std::vector<ModelRecord> mModels;
        std::vector<NpcRecord> mNpcs;
        std::vector<ItemRecord> mItems;
        std::vector<LeveledList> mLeveledLists;

        /// Types the model decodes, with what happened to them.
        std::map<std::uint32_t, TypeCount> mCounts;
        /// References whose own record could not be placed (outside any cell group, or no matching cell).
        std::uint64_t mRefsOutsideCells = 0;
        /// Form ids that pointed into a plugin the load order does not hold (stored as kUnresolvedFormId).
        std::uint64_t mUnresolvedFormIds = 0;
        /// Teleport doors (references with an XTEL) and the cell each one stands in, as (reference id, cell id), in
        /// file order. Filled in the index pass (mSkipReferences) too, where references are not decoded otherwise, so
        /// that a store can name a door's destination cell without reading every cell.
        std::vector<std::pair<FormId, FormId>> mTeleportRefCells;
        /// Subrecords the model decodes whose size or content did not fit the layout (the record is still kept).
        std::uint64_t mOddSubrecords = 0;
        /// An odd subrecord by "TYPE.SUB" for the tools.
        std::map<std::string, std::uint64_t> mOddBy;
        std::vector<Content::Error> mErrors;
        std::uint64_t mErrorsDropped = 0;
        /// The error that ended the walk, if the file is damaged past a record boundary.
        std::optional<Content::Error> mWalkError;
        std::uint64_t mRecordsWalked = 0;

        [[nodiscard]] const CellRecord* findCell(FormId id) const;
    };

    /// Parses an opened plugin. `order` must hold the plugin (by its name) and its masters for ids to resolve; ids into
    /// plugins it lacks become kUnresolvedFormId and are counted. Returns false only when the walk itself failed
    /// (mWalkError); the records before the failure are kept.
    [[nodiscard]] bool parseRecords(
        const Content::Plugin& plugin, const LoadOrder& order, const ParseLimits& limits, ParsedPlugin& out);

    /// Same on a file or on bytes already in memory (the tests use this one). False with `error` for a file that
    /// cannot be opened or is not a Skyrim SE plugin; a walk failure is in out.mWalkError and also returns false.
    [[nodiscard]] bool parseRecordsFile(const std::filesystem::path& path, const LoadOrder& order,
        const ParseLimits& limits, ParsedPlugin& out, Content::Error& error);
    [[nodiscard]] bool parseRecordsBytes(const std::string& bytes, const std::string& name, const LoadOrder& order,
        const ParseLimits& limits, ParsedPlugin& out, Content::Error& error);
}

#endif
