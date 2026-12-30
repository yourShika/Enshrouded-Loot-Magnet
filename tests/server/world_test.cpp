// Simulated players on a server (CONTRACTS.md section 11): the real settings reader, player lookup,
// magnet wrapper, hooks and passes, in a small fake world. The magnet itself and the game's answers to
// accept and loot events are models, with the checks of the real ones in their order. The game's
// machine code is the business of engine_test and loot_core_test.

#include "test_common.h"

#include "loot/loot_engine.h"
#include "loot/loot_interact.h"
#include "loot/loot_magnet.h"
#include "server/server_policy.h"

#include <cstdarg>
#include <cstddef>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <utility>

using namespace LootServer;
using namespace LootRuntime;

// The import of this program for the clock that the hooks read: the tests have their own.
extern "C" DWORD(WINAPI* __imp_GetTickCount)();

namespace
{
    constexpr std::int64_t kMetre = 1ll << 32;
    constexpr const char* kCorpse = "LootContainer_Enemy_Scavenger_Melee03";
    constexpr const char* kPlant = "Scatter_Loot_Grassland_Cattails_01_c";
    constexpr const char* kChest = "LootChest_Random_HollowHall_Sarcophagus_gold_Armor_Warrior_T6";
    constexpr std::uint32_t kRandomItem = 50000;  // + entity id: what the roll adds
    constexpr std::uint32_t kDefaultItem = 100;   // + entity id: what lies in it from the start

    std::uint32_t g_now = 5000000;
    DWORD WINAPI FakeTickCount() { return g_now; }
    std::uint64_t FakeClockUs() { return g_now * 1000ull; }

    void UseFakeClock()
    {
        DWORD old = 0;
        CHECK(VirtualProtect(&__imp_GetTickCount, sizeof(void*), PAGE_READWRITE, &old), "import table");
        __imp_GetTickCount = &FakeTickCount;
        LootInteract::g_clockUs = &FakeClockUs;
        CHECK(GetTickCount() == g_now, "fake clock");
    }

    enum Type { kLoose, kBody, kCrate, kWild };

    struct Entity
    {
        std::uint8_t pad[kEntityGuidOffset];
        const std::uint8_t* guid;
        std::uint32_t id;
        Type type;
        std::int64_t place[3];
        PickupItemData item;             // loose
        std::uint8_t offer[0x40];        // the others: the game's InteractionOfferRuntime
        std::uint8_t setup[0x54];
        LootInteract::Slot slots[8];
        std::uint8_t rolled, gone;
    };
    static_assert(offsetof(Entity, guid) == kEntityGuidOffset, "guid pointer at +0x28");

    struct Event
    {
        bool loot;                       // else an accept
        bool hand;                       // the player's own key, not the mod
        std::uint32_t player, target, offerId, tick;
        std::vector<std::uint8_t> bytes;
    };

    struct Player
    {
        std::uint32_t id = 0;
        std::uint64_t account = 0;
        std::int64_t place[3] = {};
        bool key = false;
        std::uint8_t options[0x5C0] = {};
        std::uint8_t record[0x600] = {};
        std::map<std::uint32_t, std::uint32_t> bag; // item id -> count
        std::string trace;               // everything that the magnet did for this player, and every event
        int accepts = 0, loots = 0, pickups = 0; // sent by the mod, except pickups
    };

    // The job frame of the server world: role, tick, simulation.
    std::uint8_t g_frame0[0x200];
    struct { std::uint8_t* frame; std::uint64_t index; } g_context{ g_frame0, 1 };

    struct World
    {
        std::vector<std::uint8_t> infos = std::vector<std::uint8_t>(64 * 0xA0, 0);
        std::deque<Entity> entities;     // addresses stay
        std::vector<std::unique_ptr<Player>> players;
        std::vector<Event> pending, history;
        std::vector<std::uint32_t> rollNext;
        std::uint32_t tick = 1000;
        Player* current = nullptr;       // whose magnet call runs
        bool withMod = true;
        int queries = 0;
    };
    World g;

    template <typename T>
    void Put(std::uint8_t* at, const T& value) { std::memcpy(at, &value, sizeof(value)); }
    template <typename T>
    T Get(const std::uint8_t* at)
    {
        T value;
        std::memcpy(&value, at, sizeof(value));
        return value;
    }

    Entity* Find(std::uint32_t id)
    {
        for (Entity& e : g.entities)
            if (e.id == id && !e.gone)
                return &e;
        return nullptr;
    }

    double Distance(const Player& p, const Entity& e) { return FixedDistance(p.place, e.place); }

    // ---- the game's functions that the mod calls ----

    std::uint32_t* GamePlayerId(void*, void* out)
    {
        std::memcpy(out, &g.current->id, 4);
        return static_cast<std::uint32_t*>(out);
    }
    std::uint64_t* GameTime(void*, void* out)
    {
        Put(static_cast<std::uint8_t*>(out), static_cast<std::uint64_t>(g.tick));
        return static_cast<std::uint64_t*>(out);
    }
    void* GameLookup(void*, std::uint32_t id) { return Find(id); }

    void** GameGetComponent(void* out, void* entity, std::uint64_t accessor)
    {
        auto* e = static_cast<Entity*>(entity);
        auto* result = static_cast<void**>(out);
        const bool source = e->type != kLoose;
        *result = accessor == 0x480 ? static_cast<void*>(e->place)
            : accessor == 0x4D0 && !source ? static_cast<void*>(&e->item)
            : accessor == 0x4A0 && source ? static_cast<void*>(e->offer)
            : accessor == 0x510 && (e->type == kBody || e->type == kCrate) ? static_cast<void*>(e->slots)
            : accessor == 0x520 && (e->type == kBody || e->type == kCrate) ? static_cast<void*>(e->setup) : nullptr;
        return result;
    }
    void* GameStatic(void*, std::uint64_t) { return nullptr; } // no lock, no template data
    bool GameHas(void* entity, std::uint64_t accessor) { return static_cast<Entity*>(entity)->type == kLoose && accessor == 0x4D0; }

    void GameQuery(void*, void* list, std::uint64_t, const float* box, std::uint32_t hash, std::uint8_t)
    {
        ++g.queries;
        static std::uint8_t results[4][16 * 128];
        static int next = 0;
        std::uint8_t* data = results[next++ % 4]; // the lock query runs while other results are read
        std::uint64_t count = 0;
        for (const Entity& e : g.entities)
        {
            const bool match = !e.gone && ((hash == LootPlan::kHashInventory && (e.type == kBody || e.type == kCrate)) ||
                (hash == LootPlan::kHashDestroyOnLoot && e.type == kWild) || (hash == LootPlan::kHashRandomLootLock && e.rolled != 0));
            bool inside = match;
            for (int k = 0; k < 3; ++k)
            {
                const double at = static_cast<double>(e.place[k]) / static_cast<double>(kMetre);
                inside = inside && at >= box[k] && at <= box[4 + k];
            }
            if (inside && count < 128)
                Put(data + 16 * count++, e.id);
        }
        Put(static_cast<std::uint8_t*>(list), data);
        Put(static_cast<std::uint8_t*>(list) + 8, count);
    }
    void GameListCleanup(void*, std::uint64_t, std::uint8_t) {}

    // The events of the mod are taken over after the pass, when they are filled.
    std::deque<std::vector<std::uint8_t>> g_buffers;
    std::vector<std::pair<bool, std::uint8_t*>> g_filled; // is a loot event, bytes
    void* NewEvent(bool loot, std::size_t size)
    {
        g_buffers.emplace_back(size, static_cast<std::uint8_t>(0xCD));
        g_filled.push_back({ loot, g_buffers.back().data() });
        return g_buffers.back().data();
    }
    void* GameAcceptAlloc(std::uint64_t) { return NewEvent(false, 0x18); }
    std::uint16_t GameQueueHandle(std::uint64_t) { return 7; }
    void* GameQueueStorage(std::uint64_t) { return &g; }
    void* GameEventAlloc(void*, std::uint32_t, std::uint32_t size, std::uint32_t) { return NewEvent(true, size); }
    void GameKnowledge(void*, void*, std::uint64_t, std::uint32_t) {}
    bool GameActorState(const void*, std::uint8_t) { return true; }

    // As the server's own function does it (enshrouded_server.exe 0x1662C0).
    std::uint8_t* GameRights(std::uint8_t* out, std::uint32_t player, const void* infos)
    {
        const std::uint8_t* entry = static_cast<const std::uint8_t*>(infos) + (player - 1) * 0xA0ull;
        *out = player - 1 <= 0x3FE && Get<std::uint32_t>(entry) == player ? entry[0x9D] : std::uint8_t{ 0 };
        return out;
    }
    bool GameKeyHeld(const void* input, std::uint8_t key) { return key == 8 && *static_cast<const bool*>(input); }

    // ---- what the game does ----

    void Trace(Player& p, const char* format, ...)
    {
        char text[200];
        va_list args;
        va_start(args, format);
        p.trace.append(text, static_cast<std::size_t>(std::vsnprintf(text, sizeof(text), format, args)));
        va_end(args);
    }

    void PickUp(Player& p, Entity& e)
    {
        p.bag[e.item.itemId] += e.item.amount;
        ++p.pickups;
        e.gone = 1;
    }

    // The magnet, with the places of the hooks: box, hook A, rights, hook B, hook N. Without the mod
    // the hooks are not there; with it the stubs ask only as the machine code does.
    void Magnet(void* record, std::uintptr_t gate)
    {
        Player& p = *g.current;
        const LootPatch::StubData* data = g.withMod ? g_data : nullptr;
        const bool ours = data != nullptr && data->extActive != 0 && data->extThread == GetCurrentThreadId();
        const float box = data != nullptr ? data->boxSize : 7.0f;
        Trace(p, "call gate=%d box=%g rays=%g/%g\n", gate != 0 ? 1 : 0, box, data != nullptr ? data->rayPlayer : 0.25f, data != nullptr ? data->rayItem : 0.25f);
        for (Entity& e : g.entities)
        {
            if (e.type != kLoose || e.gone)
                continue;
            const auto distance = static_cast<float>(Distance(p, e));
            if (distance > box)
                continue;
            const float extended = ours ? LootExtRangeA(record, &e, e.id, distance) : 0.0f;
            const float range = extended > 3.5f ? extended : 3.5f;
            const bool inRange = distance <= range;
            const bool allowed = (g.infos[(p.id - 1) * 0xA0 + 0x9D] & 8) != 0;
            const bool passGate = gate != 0 || (extended > 0.0f && data->scratchId == e.id);
            int hook = 2;
            if (inRange && allowed && passGate && data != nullptr && data->watched != 0)
                hook = LootHookN(record, &e, e.id, distance);
            const bool take = inRange && allowed && passGate && (hook == 1 || (hook == 2 && distance < 0.5f));
            const bool pull = inRange && allowed && passGate && hook == 2 && !take;
            Trace(p, " item %u at %g range=%g gate=%d %s\n", e.id, distance, range, passGate ? 1 : 0, take ? "take" : pull ? "pull" : "-");
            if (take)
                PickUp(p, e);
            else if (pull)
                for (int k = 0; k < 3; ++k)
                    e.place[k] += static_cast<std::int64_t>(static_cast<double>(p.place[k] - e.place[k]) * 0.1);
        }
    }

    void Send(std::uint32_t player, bool loot, std::uint32_t target, std::uint32_t offerId, bool hand, std::vector<std::uint8_t> bytes)
    {
        Event event{ loot, hand, player, target, offerId, g.tick, std::move(bytes) };
        for (const auto& p : g.players)
            if (p->id == player)
            {
                Trace(*p, "%s event for %u offer %u hand=%d tick %u:", loot ? "loot" : "accept", target, offerId, hand ? 1 : 0, g.tick);
                for (const std::uint8_t byte : event.bytes)
                    Trace(*p, "%02x", byte);
                Trace(*p, "\n");
                if (!hand)
                    ++(loot ? p->loots : p->accepts);
            }
        g.pending.push_back(event);
        g.history.push_back(std::move(event));
    }

    void TakeEvents()
    {
        for (const auto& [loot, bytes] : g_filled)
        {
            const auto player = Get<std::uint32_t>(bytes + 8);
            CHECK(player == g.current->id, "an event names the player whose call it is (%u, not %u)", player, g.current->id);
            CHECK(!loot || (bytes[0x14] == 1 && bytes[0x78] == 0), "everything, and never the bypass");
            Send(player, loot, Get<std::uint32_t>(bytes + 0xC), Get<std::uint32_t>(bytes + 0x10), false, { bytes, bytes + (loot ? 0x80 : 0x18) });
        }
        g_filled.clear();
        g_buffers.clear();
    }

    Player* PlayerById(std::uint32_t id)
    {
        for (const auto& p : g.players)
            if (p->id == id)
                return p.get();
        return nullptr;
    }

    // interaction_attempt, random_loot_on_interaction and immediate_loot_action of the server.
    void ProcessEvents()
    {
        for (const std::uint32_t id : std::exchange(g.rollNext, {}))
            if (Entity* e = Find(id); e != nullptr && e->rolled == 0)
            {
                e->rolled = 1;
                e->slots[1] = { kRandomItem + id, 1, 0 };
            }
        for (const Event& event : std::exchange(g.pending, {}))
        {
            Entity* e = Find(event.target);
            Player* p = PlayerById(event.player);
            if (e == nullptr || p == nullptr)
                continue;
            if (!event.loot)
            {
                if (Get<std::uint32_t>(e->offer + 0x28) != event.offerId)
                    continue;
                Put(e->offer + 0x18, event.player);
                Put(e->offer + 0x24, event.offerId);
                Put(e->offer + 0x28, event.offerId + 1);
                if (e->type != kWild)
                    g.rollNext.push_back(e->id);
                continue;
            }
            if (Get<std::uint32_t>(e->offer + 0x18) != event.player || Get<std::uint32_t>(e->offer + 0x24) != event.offerId)
                continue;
            for (LootInteract::Slot& slot : e->slots)
                if (!slot.Empty())
                {
                    p->bag[slot.id] += slot.count;
                    slot = {};
                }
            e->gone = e->type == kWild ? 1 : 0;
        }
    }

    // The player's own key at a source: accept now, loot a few ticks later, as the client sends it.
    void PressE(std::uint32_t player, std::uint32_t target)
    {
        Send(player, false, target, Get<std::uint32_t>(Find(target)->offer + 0x28), true, {});
    }
    void ReleaseE(std::uint32_t player, std::uint32_t target)
    {
        Send(player, true, target, Get<std::uint32_t>(Find(target)->offer + 0x24), true, {});
    }

    void Tick()
    {
        ++g.tick;
        g_now += g.tick % 3 == 0 ? 16 : 17;
        ProcessEvents();
        Put(g_frame0 + 0x6C, g.tick);
        for (const auto& p : g.players)
        {
            g.current = p.get();
            const bool option = (Get<std::uint16_t>(p->options + 0x5B8) & 0x1000) != 0;
            const std::uintptr_t gate = option || p->key ? 1 : 0; // the game's gate helper (CONTRACTS.md 8.4)
            if (g.withMod)
                LootMagnetWrapper(p->record, gate);
            else
                Magnet(p->record, gate);
            TakeEvents();
        }
        CHECK(!g.withMod || (g_data->extActive == 0 && g_data->boxSize == 7.0f && g_data->watched == 0 && g_passOwner == 0), "nothing of a call is left");
    }
    void Play(int ticks)
    {
        for (int i = 0; i < ticks; ++i)
            Tick();
    }

    // ---- building a world ----

    const std::uint8_t* Template(const char* name)
    {
        for (const auto& t : LootTables::kTemplates)
            if (std::strcmp(t.name, name) == 0)
                return t.guid;
        CHECK(false, "template %s", name);
        return nullptr;
    }

    Entity& Add(Type type, std::uint32_t id, const Player& owner, double dx, std::uint32_t item = 0)
    {
        Entity e;
        std::memset(static_cast<void*>(&e), 0, sizeof(e)); // compared as bytes
        static const std::uint8_t looseGuid[16] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16 };
        e.guid = type == kLoose ? looseGuid : Template(type == kBody ? kCorpse : type == kCrate ? kChest : kPlant);
        e.id = id;
        e.type = type;
        std::memcpy(e.place, owner.place, sizeof(e.place));
        e.place[0] += static_cast<std::int64_t>(dx * static_cast<double>(kMetre));
        if (type == kLoose)
            e.item = { item, 1, 0, 1 };
        else
        {
            Put(e.offer + 0x28, 1u); // offered with id 1, not disabled
            e.offer[0x2D] = 1;
            e.setup[0x53] = 1;
            e.slots[0] = { kDefaultItem + id, 5, 0 };
        }
        g.entities.push_back(e);
        return g.entities.back();
    }

    void SetInfo(std::uint32_t slot, std::uint64_t account, std::uint32_t generation = 1, std::uint8_t rights = 0x3F)
    {
        std::uint8_t* entry = g.infos.data() + (slot - 1) * 0xA0;
        std::memset(entry, 0, 0xA0);
        Put(entry, slot);
        Put(entry + 4, generation << 6 | (slot - 1));
        Put(entry + 8, account);
        entry[0x9D] = rights;
    }

    Player& Join(std::uint32_t id, std::uint64_t account, double x, bool autoCollect = true)
    {
        g.players.push_back(std::make_unique<Player>());
        Player& p = *g.players.back();
        p.id = id;
        p.account = account;
        p.place[0] = static_cast<std::int64_t>((1000.0 + x) * static_cast<double>(kMetre));
        p.place[1] = 50 * kMetre;
        p.place[2] = -300 * kMetre;
        Put(p.options + 0x5B8, static_cast<std::uint16_t>(autoCollect ? 0x1000 : 0));
        for (std::uint32_t offset = 0; offset + 8 <= sizeof(p.record); offset += 8)
            Put(p.record + offset, static_cast<std::uint64_t>(offset)); // accessor = its offset
        Put(p.record, static_cast<void*>(&g_context));
        Put(p.record + 0x28, static_cast<void*>(p.place));
        Put(p.record + 0x80, static_cast<void*>(p.options));
        Put(p.record + 0x2F8, static_cast<void*>(&p.key));
        Put(p.record + 0x3C8, static_cast<void*>(g.infos.data()));
        SetInfo(id, account);
        return p;
    }

    void NewWorld(bool withMod = true)
    {
        static std::uint64_t simulation = 0x1000;
        g = World{};
        g.withMod = withMod;
        std::memset(g_frame0, 0, sizeof(g_frame0));
        Put(g_frame0 + 0x30, ++simulation);
        ResetHookState();
        LootEngine::SetPassThrough(false);
        LootInteract::AttemptLine attempt;
        while (LootInteract::g_attempts.Pop(attempt)) {}
        LooseTry loose;
        while (g_looseRing.Pop(loose)) {}
    }

    void SetUpEngine()
    {
        static LootPatch::StubData data;
        data.boxSize = 7.0f;
        data.rayPlayer = data.rayItem = LootPatch::kRayVanilla;
        g_data = &data;
        g_trampoline = &Magnet;
        g_policy = &ServerPolicy;
        g_maxPlayers = 16;
        LootPlan::RecordOffsets o;
        o.basicPlayerInfos = 0x3C8;
        o.entityGrid = 0x408;
        o.interactionLock = 0x458;
        o.pickupItemStatic = 0x468;
        o.areaLoot = 0x470;
        o.areaLootOverride = 0x478;
        o.currentTransform = 0x480;
        o.dynInteractionLock = 0x498;
        o.offer = 0x4A0;
        o.knowledgeTrigger = 0x4B0;
        o.pickupItemDynamic = 0x4D0;
        o.velocity = 0x4E0;
        o.actor = 0x4E8;
        o.inventory = 0x510;
        o.inventorySetup = 0x520;
        o.acceptEvent = 0x550;
        o.lootEvent = 0x568;
        o.playerOptions = 0x80;
        o.autoCollect = 0x5B8;
        o.keyInput = 0x2F8;
        g_offsets = o;
        LootPlan::ListLayout l;
        l.countOffset = 8;
        l.capacityOffset = 0x10;
        l.allocFnOffset = 0x18;
        l.zeroOffset = 0x20;
        l.inlineOffset = 0x28;
        l.inlineCapacity = 0x20;
        g_list = l;
        g_playerPosOffset = 0x28;
        g_frame.role = 0xA1;
        g_frame.tick = 0x6C;
        g_frame.sim = 0x30;
        g_frame.worldTracking = true;
        GameFns f;
        f.playerId = &GamePlayerId;
        f.time = &GameTime;
        f.lookup = &GameLookup;
        f.getComponent = &GameGetComponent;
        f.staticComponent = &GameStatic;
        f.hasComponent = &GameHas;
        f.query = &GameQuery;
        f.listCleanup = &GameListCleanup;
        f.acceptAlloc = &GameAcceptAlloc;
        f.queueHandle = &GameQueueHandle;
        f.queueStorage = &GameQueueStorage;
        f.eventAlloc = &GameEventAlloc;
        f.knowledge = &GameKnowledge;
        f.actorState = &GameActorState;
        f.rights = &GameRights;
        f.keyHeld = &GameKeyHeld;
        g_fns = f;
        g_passChecks = PassChecks{ true, true, true, true, true };
        g_looseInstalled.store(1);
        g_partialInstalled.store(1);
        g_passEnabled.store(1);
        g_plantsAllowed.store(1);
        LootEngine::SetOptions(LootEngine::Options{});
    }

    // ---- the settings, from text as on a real server ----

    std::vector<std::unique_ptr<ServerRules>> g_rulesKept; // no hook may see freed rules
    std::string Entry(std::uint64_t account, const std::string& more = "", bool enabled = true)
    {
        return "\"" + FormatKey(account) + R"(":{"enabled":)" + (enabled ? "true" : "false") +
            R"(,"categories":["ground_pickables","enemy_corpses","world_chests"],"label":"Geheimname","consent":{"confirmed_by_player":true,"at":"2026-12-24T12:00:00Z"})" +
            (more.empty() ? "" : "," + more) + "}";
    }
    void Rules(const std::string& players, bool enabled = true, int perTick = 4, const std::string& everyone = "")
    {
        const std::string text = std::string(R"({"schema":1,"revision":1,"observe_only":false,"enabled":)") + (enabled ? "true" : "false") +
            R"(,"limits":{"categories":["ground_pickables","enemy_corpses","world_chests"],"max_radius_m":8.0,"events_per_player_pass":2,"events_per_tick":)" +
            std::to_string(perTick) + "}," + (everyone.empty() ? "" : "\"everyone\":" + everyone + ",") + R"("players":{)" + players + "}}";
        ParseReport report;
        g_rulesKept.push_back(std::make_unique<ServerRules>());
        CHECK(ParseSettings(text, *g_rulesKept.back(), report), "settings: %s", report.error.c_str());
        TakeLog(report.notes);
        PublishRules(g_rulesKept.back().get());
        g_eventsPerTick = static_cast<std::uint32_t>(perTick);
    }

    // The lines that the hooks leave for the log.
    std::vector<LootInteract::EndReason> TakeHookLog()
    {
        std::vector<LootInteract::EndReason> ends;
        char text[1024];
        LootInteract::AttemptLine attempt;
        while (LootInteract::g_attempts.Pop(attempt))
        {
            TakeLog(LootInteract::FormatAttempt(attempt, text, sizeof(text)));
            ends.push_back(static_cast<LootInteract::EndReason>(attempt.info.end));
        }
        LooseTry loose;
        while (g_looseRing.Pop(loose))
            TakeLog(FormatLooseTry(loose, text, sizeof(text)));
        return ends;
    }

    std::uint32_t Bag(const Player& p, std::uint32_t item)
    {
        const auto found = p.bag.find(item);
        return found != p.bag.end() ? found->second : 0;
    }
    int ModEvents() // of all players
    {
        int count = 0;
        for (const Event& e : g.history)
            count += e.hand ? 0 : 1;
        return count;
    }

    // ---- the scenario of the brief ----

    // A opted in, B known but off, C unknown. Each has the same things around him.
    struct Outcome
    {
        std::string trace[3], entities[3];
        int accepts[3], loots[3], pickups[3];
        std::map<std::uint32_t, std::uint32_t> bags[3];
    };
    Outcome PlayBrief(bool withMod)
    {
        Rules(Entry(kAccountA, R"("radius_m":{"ground_pickables":8.0})") + "," + Entry(kAccountB, "", false));
        NewWorld(withMod);
        g_now = 5000000;
        const std::uint64_t accounts[3] = { kAccountA, kAccountB, kAccountC };
        for (int i = 0; i < 3; ++i)
            Join(3 + i, accounts[i], 100.0 * i);
        for (std::uint32_t i = 0; i < 3; ++i)
        {
            const std::uint32_t base = 1000 * (i + 1);
            const Player& p = *g.players[i];
            int n = 0;
            for (const double distance : { 0.3, 2.0, 3.4, 5.0, 7.5 })
                Add(kLoose, base + ++n, p, distance, 600 + n);
            Add(kBody, base + 11, p, -2.0);
            Add(kBody, base + 12, p, -5.0);
            Add(kCrate, base + 13, p, 1.5);
            Add(kWild, base + 14, p, 2.5);
        }
        for (int t = 0; t < 600; ++t)
        {
            for (std::uint32_t i = 1; i < 3; ++i) // B and C play by hand: E at a body and the crate, key held for a while
            {
                const std::uint32_t base = 1000 * (i + 1);
                if (t == 200 || t == 300)
                    PressE(3 + i, base + (t == 200 ? 11 : 13));
                if (t == 206 || t == 306)
                    ReleaseE(3 + i, base + (t == 206 ? 11 : 13));
                g.players[i]->key = t >= 400 && t < 420;
            }
            Tick();
        }
        TakeHookLog();
        Outcome out{};
        for (std::uint32_t i = 0; i < 3; ++i)
        {
            const Player& p = *g.players[i];
            out.trace[i] = p.trace;
            out.accepts[i] = p.accepts;
            out.loots[i] = p.loots;
            out.pickups[i] = p.pickups;
            out.bags[i] = p.bag;
            for (const Entity& e : g.entities)
                if (e.id / 1000 == i + 1)
                    out.entities[i].append(reinterpret_cast<const char*>(&e), sizeof(e));
        }
        return out;
    }

    void TestBrief()
    {
        const Outcome vanilla = PlayBrief(false), modded = PlayBrief(true);
        CHECK(modded.accepts[0] == 4 && modded.loots[0] == 4 && modded.pickups[0] == 5, "A: two bodies, a crate, a plant and all five items (%d/%d/%d)", modded.accepts[0],
            modded.loots[0], modded.pickups[0]);
        CHECK(vanilla.accepts[0] == 0 && vanilla.loots[0] == 0 && vanilla.pickups[0] == 3, "without the mod A has the three near ones (%d)", vanilla.pickups[0]);
        for (int i = 1; i < 3; ++i)
        {
            const char* who = i == 1 ? "B" : "C";
            CHECK(modded.accepts[i] == 0 && modded.loots[i] == 0, "%s: no event of the mod", who);
            CHECK(vanilla.trace[i].size() > 10000 && vanilla.trace[i] == modded.trace[i], "%s: every magnet call and every event is the same, byte by byte (%zu bytes)", who,
                vanilla.trace[i].size());
            CHECK(vanilla.entities[i] == modded.entities[i] && vanilla.bags[i] == modded.bags[i] && vanilla.pickups[i] == 3 && vanilla.bags[i].size() == 7,
                "%s: the same world and the same bag (%zu items)", who, vanilla.bags[i].size());
        }
        std::printf("scenario of the brief: A %d accepts, %d loot events; B and C none, %zu and %zu trace bytes equal to vanilla\n", modded.accepts[0], modded.loots[0],
            vanilla.trace[1].size(), vanilla.trace[2].size());
    }

    // The mod is there but may do nothing: main switch, observe only and nobody released.
    void TestOffIsVanilla()
    {
        const auto play = [](bool withMod, bool passThrough) {
            NewWorld(withMod);
            LootEngine::SetPassThrough(passThrough);
            g_now = 5000000;
            Player& a = Join(3, kAccountA, 0);
            Add(kLoose, 1, a, 3.0, 601);
            Add(kLoose, 2, a, 6.0, 602);
            Add(kBody, 11, a, 2.0);
            Play(300);
            TakeHookLog();
            LootEngine::SetPassThrough(false);
            return a.trace;
        };
        Rules(Entry(kAccountA));
        const std::string vanilla = play(false, false);
        CHECK(play(true, true) == vanilla, "observe only after arming: every hook passes through");
        CHECK(play(true, false) != vanilla, "(on, it is not the same)");
        Rules(Entry(kAccountA), false);
        CHECK(play(true, false) == vanilla, "main switch off");
        Rules("");
        CHECK(play(true, false) == vanilla, "nobody released");
        PublishRules(nullptr);
        CHECK(play(true, false) == vanilla, "no settings file");
    }

    // ---- two released players at one source ----

    struct Pair
    {
        Player *a, *b;
    };
    Pair TwoPlayers(const std::string& moreA, const std::string& moreB)
    {
        Rules(Entry(kAccountA, moreA) + "," + Entry(kAccountB, moreB));
        NewWorld();
        Player& a = Join(3, kAccountA, 0);
        Player& b = Join(4, kAccountB, 0.5);
        return { &a, &b };
    }
    std::string Exclude(std::uint32_t item)
    {
        char text[40];
        std::snprintf(text, sizeof(text), R"("exclude":["0x%08X"])", item);
        return text;
    }

    void TestTwoAtOneBody()
    {
        // Different lists, nothing in the body is on them: one accept and one loot event in total.
        Pair p = TwoPlayers(Exclude(77), Exclude(88));
        Add(kBody, 11, *p.a, 2.0);
        Play(300);
        CHECK(ModEvents() == 2 && p.a->accepts + p.b->accepts == 1 && p.a->loots + p.b->loots == 1 && p.a->accepts == p.a->loots, "one accept, one loot event, by one of them (%d)",
            ModEvents());
        CHECK(Bag(*p.a, kDefaultItem + 11) + Bag(*p.b, kDefaultItem + 11) == 5 && Bag(*p.a, kRandomItem + 11) + Bag(*p.b, kRandomItem + 11) == 1, "everything arrived once");
        TakeHookLog();

        // On A's list and visible before the accept: A does not touch it, B may take it.
        p = TwoPlayers(Exclude(kDefaultItem + 11), "");
        Add(kBody, 11, *p.a, 2.0);
        Play(300);
        CHECK(p.a->accepts == 0 && p.a->loots == 0 && p.b->accepts == 1 && p.b->loots == 1 && Bag(*p.b, kDefaultItem + 11) == 5, "A leaves it, B has it");
        bool excluded = false;
        for (const LootInteract::EndReason end : TakeHookLog())
            excluded = excluded || end == LootInteract::kEndExcluded;
        CHECK(excluded, "the log says why A left it");

        // Only seen after A's accept (D18): it stays, B's mod does not take over, E of everybody works.
        for (const bool crate : { true, false })
        {
            p = TwoPlayers(Exclude(kRandomItem + 11), "");
            Player& c = Join(5, kAccountC, 1.0);
            p.b->place[0] += 100 * kMetre; // so that A is first
            Entity& source = Add(crate ? kCrate : kBody, 11, *p.a, 2.0);
            Play(100);
            CHECK(p.a->accepts == 1 && p.a->loots == 0 && source.rolled == 1, "A accepted, saw the rolled item and stopped");
            p.b->place[0] -= 100 * kMetre;
            Play(600);
            CHECK(p.b->accepts == 0 && ModEvents() == 1 && source.slots[0].count == 5 && source.slots[1].count == 1, "nothing is taken, by nobody's mod");
            PressE(c.id, 11);
            Play(5);
            ReleaseE(c.id, 11);
            Play(5);
            CHECK(Bag(c, kDefaultItem + 11) == 5 && Bag(c, kRandomItem + 11) == 1 && ModEvents() == 1, "C, without any mod, opens it by hand and gets everything");
            TakeHookLog();
        }
    }

    // ---- changes while it runs ----

    void TestSwitches()
    {
        // Switched off between the accept and the loot event.
        const struct { const char* what; std::function<void()> change; } changes[] = {
            { "player off", [] { Rules(Entry(kAccountA, "", false)); } }, { "player gone from the file", [] { Rules(""); } },
            { "main switch off", [] { Rules(Entry(kAccountA), false); } }, { "file gone", [] { PublishRules(nullptr); } },
            { "observe only", [] { LootEngine::SetPassThrough(true); } },
            { "category off", [] { Rules(Entry(kAccountA).replace(Entry(kAccountA).find("\"enemy_corpses\","), 16, "")); } },
            { "another account in the slot", [] { SetInfo(3, kAccountC, 2); } } };
        for (const auto& change : changes)
        {
            Rules(Entry(kAccountA));
            NewWorld();
            Player& a = Join(3, kAccountA, 0);
            const Entity& body = Add(kBody, 11, a, 2.0);
            for (int i = 0; i < 200 && a.accepts == 0; ++i)
                Tick();
            CHECK(a.accepts == 1 && a.loots == 0, "accepted");
            change.change();
            Play(300);
            CHECK(a.accepts == 1 && a.loots == 0 && body.slots[0].count == 5, "%s after the accept: no loot event", change.what);
            LootEngine::SetPassThrough(false);
            TakeHookLog();
        }

        // The own option "auto-collect" off: no loose item from afar, the rest goes on.
        Rules(Entry(kAccountA));
        NewWorld();
        Player& a = Join(3, kAccountA, 0, false);
        Add(kLoose, 1, a, 2.0, 601);
        Add(kLoose, 2, a, 6.0, 602);
        Add(kWild, 14, a, 2.5);
        Add(kBody, 11, a, 2.0);
        Play(300);
        CHECK(a.pickups == 0 && a.loots == 1 && Bag(a, kDefaultItem + 11) == 5 && a.trace.find("box=7 ") != std::string::npos && a.trace.find("box=9") == std::string::npos,
            "auto-collect off: only the body (%d items, %d loot events)", a.pickups, a.loots);
        Put(a.options + 0x5B8, static_cast<std::uint16_t>(0x1000));
        Play(300);
        CHECK(a.pickups == 2 && a.loots == 2, "on again: items and plant (%d, %d)", a.pickups, a.loots);
        TakeHookLog();

        // The own list also holds for the game's own pickup, except while the player holds the key.
        Rules(Entry(kAccountA, Exclude(601)));
        NewWorld();
        Player& listed = Join(3, kAccountA, 0);
        Add(kLoose, 1, listed, 0.3, 601);
        Add(kLoose, 2, listed, 5.0, 601);
        Add(kLoose, 3, listed, 5.0, 602);
        Play(300);
        CHECK(listed.pickups == 1 && Bag(listed, 602) == 1, "an excluded item stays, near and far");
        listed.key = true;
        Play(10);
        CHECK(Bag(listed, 601) == 1, "by hand it can be taken");
        // The key doesn't make the reach smaller.
        Add(kLoose, 4, listed, 5.0, 602);
        Play(60);
        CHECK(Bag(listed, 602) == 2 && Bag(listed, 601) == 1, "key held: far items still come, excluded ones don't (%d, %d)", Bag(listed, 602), Bag(listed, 601));
        TakeHookLog();

        // The radius of the player, then a larger one.
        Rules(Entry(kAccountA, R"("radius_m":{"enemy_corpses":4.0,"ground_pickables":4.0})"));
        NewWorld();
        Player& reach = Join(3, kAccountA, 0);
        Add(kBody, 11, reach, 6.0);
        Add(kLoose, 1, reach, 6.0, 601);
        Play(200);
        CHECK(ModEvents() == 0 && reach.pickups == 0, "6 m away, 4 m allowed");
        Rules(Entry(kAccountA, R"("radius_m":{"enemy_corpses":7.0,"ground_pickables":7.0})"));
        Play(200);
        CHECK(reach.loots == 1 && reach.pickups == 1, "7 m allowed: live, without a restart");
        TakeHookLog();

        // Rule 9: a guest gets no bodies, chests and plants, until the rights change.
        Rules(Entry(kAccountA));
        NewWorld();
        Player& guest = Join(3, kAccountA, 0);
        SetInfo(3, kAccountA, 1, 0x01);
        Add(kBody, 11, guest, 2.0);
        Add(kCrate, 13, guest, 1.0);
        Add(kWild, 14, guest, 2.5);
        Add(kLoose, 1, guest, 5.0, 601);
        Play(200);
        CHECK(ModEvents() == 0 && guest.pickups == 0, "a guest: nothing");
        SetInfo(3, kAccountA, 1, 0x3F);
        Play(300);
        CHECK(guest.loots == 3 && guest.pickups == 1, "with the rights: everything (%d, %d)", guest.loots, guest.pickups);
        TakeHookLog();
    }

    // ---- slots and many players ----

    void TestSlots()
    {
        Rules(Entry(kAccountA));
        NewWorld();
        Player& p = Join(3, kAccountA, 0);
        Add(kBody, 11, p, 2.0);
        Play(100);
        CHECK(p.loots == 1, "A");
        SetInfo(3, kAccountC, 2); // A left, C got the slot
        Add(kBody, 12, p, 2.0);
        Add(kLoose, 1, p, 5.0, 601);
        Play(200);
        CHECK(p.loots == 1 && p.pickups == 0, "C in the same slot: nothing");
        SetInfo(3, kAccountA, 3);
        Play(200);
        CHECK(p.loots == 2 && p.pickups == 1, "A reconnected: on again without a new release");
        TakeHookLog();

        // 16 players with ids up to 64, every second one released, one entry damaged.
        std::string players;
        for (std::uint32_t i = 0; i < 16; i += 2)
            players += (players.empty() ? "" : ",") + Entry(0xB000 + i);
        Rules(players);
        NewWorld();
        for (std::uint32_t i = 0; i < 16; ++i)
        {
            const Player& player = Join(4 * (i + 1), 0xB000 + i, 50.0 * i);
            Add(kBody, 100 + i, player, 2.0);
            Add(kLoose, 200 + i, player, 5.0, 601);
        }
        g.infos[(4 * 7 - 1) * 0xA0] ^= 0x55; // number 6: the id in his entry is wrong
        Play(400);
        for (std::uint32_t i = 0; i < 16; ++i)
        {
            const Player& player = *g.players[i];
            const int expected = i % 2 == 0 && i != 6 ? 1 : 0;
            CHECK(player.accepts == expected && player.loots == expected && player.pickups == expected, "player %u: %d/%d/%d", i, player.accepts, player.loots, player.pickups);
        }
        std::map<std::uint32_t, int> perTick;
        for (const Event& e : g.history)
            ++perTick[e.tick];
        for (const auto& [tick, count] : perTick)
            CHECK(count <= 4, "tick %u: %d events, 4 allowed for all together", tick, count);
        TakeHookLog();
    }

    // The defaults: for everybody but one player who is off and one whose entry has a mistake. No chests.
    void TestEveryone()
    {
        const char* const defaults = R"({"enabled":true,"categories":["ground_pickables","enemy_corpses"]})";
        Rules(Entry(0xB003, "", false) + "," + Entry(0xB005, R"("radius_m":5)"), true, 4, defaults);
        NewWorld();
        for (std::uint32_t i = 0; i < 16; ++i)
        {
            const Player& player = Join(4 * (i + 1), 0xB000 + i, 50.0 * i);
            Add(kBody, 100 + i, player, 2.0);
            Add(kLoose, 200 + i, player, 5.0, 601);
            Add(kCrate, 300 + i, player, 1.5);
        }
        Play(400);
        for (std::uint32_t i = 0; i < 16; ++i)
        {
            const Player& player = *g.players[i];
            const int expected = i != 3 && i != 5 ? 1 : 0;
            CHECK(player.accepts == expected && player.loots == expected && player.pickups == expected, "player %u: %d/%d/%d", i, player.accepts, player.loots, player.pickups);
        }
        SetInfo(16, 0xC000, 2); // player 3 left, somebody new got the slot
        Play(200);
        CHECK(g.players[3]->loots == 1 && g.players[3]->pickups == 1, "a new player counts at once, without a restart");
        TakeHookLog();
    }

    // Another role than the server's changes nothing and is counted.
    void TestRoles()
    {
        Rules(Entry(kAccountA));
        for (const std::uint8_t role : { std::uint8_t{ 1 }, std::uint8_t{ 2 }, std::uint8_t{ 0xFF } })
        {
            NewWorld();
            Player& a = Join(3, kAccountA, 0);
            Add(kBody, 11, a, 2.0);
            Add(kLoose, 1, a, 5.0, 601);
            g_frame0[0xA1] = role;
            const std::uint32_t before = g_unknownRoles.load() + g_clientCalls.load();
            Play(100);
            CHECK(ModEvents() == 0 && a.pickups == 0 && g.queries == 0 && g_unknownRoles.load() + g_clientCalls.load() == before + 100, "role %u", role);
        }
    }
}

int main()
{
    UseFakeClock();
    SetUpEngine();
    TestBrief();
    TestOffIsVanilla();
    TestTwoAtOneBody();
    TestSwitches();
    TestSlots();
    TestEveryone();
    TestRoles();
    CHECK(g_entryFaults.load() == 0 && g_looseFaults.load() == 0 && g_passFaults.load() == 0 && g_overlapSeen.load() == 0 && PolicyFaults() == 0, "no fault");
    CHECK(g_log.size() > 20, "the lines of the hooks were looked through (%zu)", g_log.size());
    PublishRules(nullptr);
    return Finish("world_test");
}
