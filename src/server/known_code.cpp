#include "server/known_code.h"

#include "server/known_code_table.h"

namespace LootServer
{
    namespace
    {
        constexpr std::size_t kPlaces = sizeof(kKnownCode) / sizeof(kKnownCode[0]);

        std::uint64_t BehindJump(const MinimapImage::ImageView& image, std::uint64_t jump)
        {
            std::uint8_t opcode = 0;
            std::int32_t relative = 0;
            if (!image.ReadRva(jump, opcode) || opcode != 0xE9 || !image.ReadRva(jump + 1, relative))
                return 0;
            const std::int64_t target = static_cast<std::int64_t>(jump) + 5 + relative;
            return target > 0 && target < static_cast<std::int64_t>(image.size) ? static_cast<std::uint64_t>(target) : 0;
        }

        // FNV-1a 64, every address field read as zero.
        std::uint64_t HashOf(const std::uint8_t* code, const KnownCode& known)
        {
            std::uint64_t hash = 0xCBF29CE484222325ull;
            const std::uint16_t* field = kAddressFields + known.firstField;
            const std::uint16_t* const end = field + known.fields;
            for (std::uint32_t i = 0; i < known.length; ++i)
            {
                if (field != end && i >= *field + 4u)
                    ++field;
                const bool address = field != end && i >= *field;
                hash = (hash ^ (address ? 0u : code[i])) * 0x100000001B3ull;
            }
            return hash;
        }
    }

    std::vector<CodePlace> PlacesOf(const MinimapImage::ImageView& image, const LootPlan::Plan& plan)
    {
        const auto& h = plan.helpers;
        constexpr std::uint64_t kQueryJump = 32;
        return {
            { "magnet", plan.magnet },
            { "query", h[LootPlan::kHelperQuery] },
            { "query (behind the jump)", h[LootPlan::kHelperQuery] != 0 ? BehindJump(image, h[LootPlan::kHelperQuery] + kQueryJump) : 0 },
            { "lookup", h[LootPlan::kHelperLookup] },
            { "getComponent", h[LootPlan::kHelperGetComponent] },
            { "playerId", h[LootPlan::kHelperPlayerId] },
            { "time", h[LootPlan::kHelperTime] },
            { "acceptAlloc", h[LootPlan::kHelperAcceptAlloc] },
            { "queueHandle", h[LootPlan::kHelperQueueHandle] },
            { "queueStorage", h[LootPlan::kHelperQueueStorage] },
            { "eventAlloc", h[LootPlan::kHelperEventAlloc] },
            { "knowledge", h[LootPlan::kHelperKnowledge] },
            { "isRemote", h[LootPlan::kHelperIsRemote] },
            { "staticComponent", h[LootPlan::kHelperStatic] },
            { "hasComponent", h[LootPlan::kHelperHas] },
            { "listAlloc", h[LootPlan::kHelperListAllocFn] },
            { "listCleanup", h[LootPlan::kHelperListCleanup] },
            { "canTake", h[LootPlan::kHelperCanTake] },
            { "actorState", h[LootPlan::kHelperActorState] },
            { "keyHeld", plan.keyHeld },
            { "keyHeld (behind the jump)", plan.keyHeld != 0 ? BehindJump(image, plan.keyHeld) : 0 },
        };
    }

    const char* FirstUnknownCode(const MinimapImage::ImageView& image, const LootPlan::Plan& plan)
    {
        const std::vector<CodePlace> places = PlacesOf(image, plan);
        for (std::size_t i = 0; i < places.size(); ++i)
        {
            const std::uint8_t* code = i < kPlaces && places[i].rva != 0 ? image.At(places[i].rva, kKnownCode[i].length) : nullptr;
            if (code == nullptr || HashOf(code, kKnownCode[i]) != kKnownCode[i].hash)
                return places[i].name;
        }
        return nullptr;
    }

    std::vector<std::uint16_t> AddressFieldsOf(std::size_t place)
    {
        const std::uint16_t* first = kAddressFields + kKnownCode[place].firstField;
        return { first, first + kKnownCode[place].fields };
    }

    std::size_t LengthOf(std::size_t place) { return kKnownCode[place].length; }
}
