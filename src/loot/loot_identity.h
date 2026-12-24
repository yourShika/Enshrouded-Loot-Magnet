#pragma once

// Who the own player is, and what he wants: the client's answer to LootCore::PolicyFn
// (analysis/CONTRACTS.md 8.1). Client build only; loot_server.dll has its own provider.
//
// Source: client_player_focus, a system that only the game client has. In every frame of a world it
// walks the networked players and compares the entity id of each with LocalPlayerData+4. Build
// 27410447:
//   2B810F  mov r8d,58h; lea rdx,[rbp-29h]; mov rsi,rcx    the iterator's record buffer
//   2B8150  mov rbx,[rbp+1Fh]                              record slot 9: LocalPlayerData
//   2B8154  lea rdx,[rbp+6Fh]; mov rcx,rsi; call 9C6710    entity id of the current record
//   2B8160  mov rdx,rbx; mov ecx,[rax]; call 3C0AA0        LocalPlayerData+4 == id?
//   2B816A  test al,al; je next
// The operand of the last call is redirected to a stub, which hands the record to
// LootFocusCompare. That gives the same answer and copies the id and the position (record slot 2,
// RenderTransform) on a match. No answer = nobody is local. There is no fallback to the first
// player, the camera or a distance.

#include "loot/loot_magnet.h"
#include "loot/player_policy.h"
#include "rework/exe_image.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace LootIdentity
{
    constexpr std::uint32_t kRecordSize = 0x58;
    constexpr std::uint32_t kTransformSlot = 2;
    constexpr std::uint32_t kLocalPlayerSlot = 9;

    struct Site
    {
        std::uint64_t function = 0;    // client_player_focus
        std::uint64_t call = 0;        // the compare call; its operand is call + 1
        std::uint8_t vanilla[5] = {};  // its bytes
        std::int8_t recordDisp = 0;    // rbp offset of the record
    };
    // Pure. False with the reason in message: not this game client, or another build of the function.
    bool ResolveSite(const MinimapImage::ImageView& image, Site& site, char* message, std::size_t messageSize);

    // lea r8,[rbp+recordDisp]; mov r9,rsi; jmp [rip+0]; dq target. The game's return address stays
    // on top, so the target returns straight to the game.
    constexpr std::size_t kStubSize = 21;
    void BuildStub(const Site& site, std::uint64_t target, std::uint8_t (&out)[kStubSize]);

    enum InstallResult : int
    {
        kInstalled,
        kInstallRetry,  // the threads could not be stopped right now
        kInstallFailed, // final
    };
    // Worker thread, at any time: only the operand of one call changes.
    InstallResult Install(const Site& site, char* message, std::size_t messageSize);

    // The last match, written by the game's client thread.
    struct Sample
    {
        std::uint32_t id = 0;       // 0 = never
        std::uint32_t tickMs = 0;   // GetTickCount
        std::int64_t pos[3] = {};
    };
    bool ReadSample(Sample& out);   // false: none yet
    void ResetSample();             // tests

    // ---- what the worker publishes for ClientPolicy (single stores, relaxed loads) ----
    // (world generation << 32) | local player id, one atomic value; 0 = nobody. A magnet call is
    // ours only if both match, so an id identified in an earlier world is nobody in a new one even
    // before the worker runs.
    extern std::atomic<std::uint64_t> g_localIdentity;
    constexpr std::uint64_t PackIdentity(std::uint32_t world, std::uint32_t playerId)
    {
        return world == 0 || playerId == 0 ? 0 : (static_cast<std::uint64_t>(world) << 32) | playerId;
    }
    // Activate, Deactivate and Unload store it, never the worker. So Deactivate holds at once, whatever
    // a worker round that runs right now still publishes. False: kVanilla for everybody.
    extern std::atomic<bool> g_active;
    extern std::atomic<std::uint32_t> g_effective;      // effective row bits
    extern std::atomic<std::uint32_t> g_uiOpen;         // world map or another window with a pointer
    extern std::atomic<float> g_groundRadius, g_dropsRadius, g_corpseRadius, g_chestRadius;
    extern std::atomic<std::uint32_t> g_corpseDelayMs;  // extra wait for corpses
    using FilterFn = const LootFilter::ItemFilter* (*)();
    extern std::atomic<FilterFn> g_filter;

    // LootCore::PolicyFn of the client: the proven own player collects by the published rows and
    // radii, everybody else is vanilla. With a window open or all rows off: kFilterOnly.
    LootCore::Decision ClientPolicy(const LootCore::MagnetCall& call, LootCore::PlayerPolicy& out);
}

extern "C" bool LootFocusCompare(std::uint32_t id, const void* localPlayerData, const void* record, const void* context);

namespace LootRuntime
{
    enum LocalMode : int { kLocalUnknown = 0, kLocalSolo = 1, kLocalHost = 2 };
    enum LocalProof : int
    {
        kProofNone = 0,
        kProofId = 1,       // the game's own local player id equals the server player's id
        kProofHeld = 2,     // proven earlier in this world
    };

    // What the client itself says about our own player. The sample comes from client_player_focus,
    // only when its record is the entity LocalPlayerData names, so it is never another player's
    // position.
    struct LocalEvidence
    {
        std::uint32_t id = 0;               // entity id from LocalPlayerData, 0 = no verified sample
        const std::int64_t* pos = nullptr;  // position of the same sample
        bool fresh = false;                 // the sample is less than kEvidenceFreshMs old
        std::uint32_t world = 0;            // g_worldGeneration
        bool worldTracked = false;          // world changes are detected (FrameLayout::worldTracking)
        bool worldConflict = false;         // WorldConflict(): nobody may be local
    };

    struct LocalResult
    {
        std::uint32_t localId = 0;
        LocalMode mode = kLocalUnknown;
        int playersSeen = 0;
        bool notIdentified = false; // no unique match (reason 6)
        bool grace = false;         // localId kept from the last identification (< kLocalGraceMs)
        bool refusedSwitch = false; // a player other than the identified one, without proof
        bool ringOverflow = false;  // the ring evicted a fresh player: nobody is identified
        bool worldConflict = false; // the server worlds keep changing: nobody is identified
        LocalProof proof = kProofNone;
        double matchDistance = -1.0; // local (or only) player to the sample, -1 = unknown
    };

    // State the rule keeps between calls (worker only). Zero = nothing known yet.
    struct LocalHistory
    {
        std::uint32_t world = 0;          // the generation everything below except the proofs belongs to
        std::uint32_t localId = 0;        // player proven to be ours in this world
        std::uint32_t identifiedTick = 0; // last positive proof of localId
        std::uint32_t multiTick = 0;      // last time two or more distinct players were seen
        bool posProven = false;           // a server position matched our sample within 3 m once (O5)
        bool idProven = false;            // the player with our id was within 3 m of our sample once

        void ClearIdentity()
        {
            localId = 0;
            identifiedTick = 0;
            multiTick = 0;
        }
    };

    constexpr double kLocalMatchM = 3.0;          // positions agree: scale and id numbering confirmed
    constexpr double kLocalFarM = 20.0;           // the player with our id this far from our sample is not us
    constexpr std::uint32_t kLocalGraceMs = 1000; // keep a lost identification this long
    constexpr std::uint32_t kEvidenceFreshMs = 1000; // a sample this old proves nothing
    constexpr std::uint32_t kUntrackedHoldMs = 10000; // solo, world changes not detected: keep an identity this long

    // docs/loot-menu.md 2.5 and 9.9. Nobody is local without a positive proof in this server
    // world, the first player of a world included (R2-1). Nothing is inferred from "only one
    // player is there", from a player standing close, or from gaps in the calls.
    // - Proof: the player whose server entity id equals the fresh sample's id. The game derives a
    //   player's entity id from the session handle, (handle & 3Fh) + 1, with the same function
    //   (0x3BB1A0) for LocalPlayerData and for the server's own player lookups. A position can
    //   only veto it: never when our sample is more than 20 m away (once positions have matched),
    //   and while hosting not before the player with our id was within 3 m once (idProven).
    // - Without a fresh sample (feed gaps), solo keeps the player proven in this world (10 s at
    //   most when world changes are not detected). While hosting, or within 10 min of a second
    //   player, only for 1 s.
    // - A fresh sample always beats a kept identity.
    // - After a fresh ring eviction (PlayerRing::Overflowed) or during a world conflict: nobody.
    LocalResult IdentifyLocalPlayer(const PlayerRing& ring, std::uint32_t now, const LocalEvidence& evidence, LocalHistory& history);
}
