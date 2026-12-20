#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
// Prefix of Kerosene's public addon ABI 1.0. Unused pointer positions
// are kept to preserve the layout. See Kerosene/include/kerosene_addon.h.
using Action = void (*)(void*);
using Menu = uint32_t;
using Item = uint32_t;
struct AddonInfo {
    uint32_t size, major, minor, flags;
    char id[65], name[97], version[33];
};
struct Api {
    uint32_t size, major, minor, initReason;
    uint32_t keroseneMajor, keroseneMinor, kerosenePatch, gameBuild;
    const char* keroseneVersion;
    void* context;
    void (*unusedBeforeMenu[3])();
    Menu (*createMenu)(void*, const char*);
    void (*unusedMenuVisibility)();
    Item (*addAction)(void*, Menu, const char*, const char*, Action, void*);
    void (*unusedBeforeNotify[13])();
    void (*notify)(void*, const char*);
    void (*log)(void*, int32_t, const char*);
};
static_assert(sizeof(AddonInfo) == 212);
static_assert(offsetof(Api, createMenu) == 72);
static_assert(offsetof(Api, notify) == 200);
static_assert(offsetof(Api, log) == 208);

constexpr uint32_t kBuild = 1794606036;
constexpr uint64_t kPlayerPed = 0x6471F11FF69D8A77;
constexpr uint64_t kVehicleUsing = 0xE5D157829F6B52FE;
constexpr uint64_t kGetInventoryChild = 0xD4C7C4BB3265B7A0;
constexpr uint64_t kRemoveInventoryItem = 0x3785B81DE362C478;
constexpr uint32_t kTrunkSlot = 0x23C538BE;
constexpr uintptr_t kResolveVehicle = 0x00D35050;
// This dispatcher checks both inventory paths. Calling its first callee
// directly misses vehicles whose trunk is found by the fallback.
constexpr uintptr_t kFindTrunk = 0x016A4570;
constexpr uintptr_t kFindDefinition = 0x00B1ED80;
constexpr uintptr_t kCatalogOwner = 0x09DF78E0;
constexpr size_t kChildren = 0x10;
constexpr size_t kTrunkGuid = 0x20;
constexpr size_t kDefinitionRef = 0x38;
constexpr size_t kInventorySlot = 0x40;

struct Capacity {
    unsigned bags;
    uint32_t item;
    const char* label;
    void* ref;
};
Capacity sizes[] = {
    {2, 0x37055C7C, "2 bags", nullptr},
    {4, 0x53511513, "4 bags", nullptr},
    {6, 0xD9F82267, "6 bags", nullptr},
    {8, 0x151E18AE, "8 bags", nullptr},
    {10, 0xC6986959, "10 bags", nullptr},
    {16, 0x700FBC49, "16 bags (experimental)", nullptr},
};
struct EntityRef { uint64_t a, b; };
struct Trunk {
    void* row;
    void* definition;
    EntityRef guid;
    int32_t inventory;
    uint16_t children;
};
struct Change {
    EntityRef vehicle;
    Trunk original;
    void* installed;
};
enum class TrunkError { None, NoVehicle, UnresolvedVehicle, NoTrunk, InvalidTrunk, ReadFault };
struct StashEntries {
    std::array<EntityRef, 16> items{};
    unsigned count{};
};
struct ClearPreview {
    EntityRef vehicle;
    EntityRef trunk;
    int32_t inventory;
    StashEntries entries;
    ULONGLONG expires;
};

const Api* api;
uintptr_t base;
Change change{};
ClearPreview clearPreview{};
void (*nativeInit)(uint64_t);
void (*nativePush)(uint64_t);
uint64_t* (*nativeCall)();
BOOL (*nativeExists)(uint64_t);

bool same(EntityRef a, EntityRef b) {
    return a.a == b.a && a.b == b.b;
}

// Engine GUIDs store each half as a uint64_t. Inventory natives take the
// high and low words of each half in that order (the game converter at 0x010FF7B0).
EntityRef scriptGuid(EntityRef guid) {
    return {(guid.a << 32) | (guid.a >> 32), (guid.b << 32) | (guid.b >> 32)};
}

constexpr uint32_t joaat(const char* label) {
    uint32_t hash = 0;
    for (; *label; ++label) {
        hash += static_cast<unsigned char>(*label);
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    return hash + (hash << 15);
}

bool isStashSlot(uint32_t slot) {
    constexpr uint32_t stashSlots[] = {
        joaat("slotid_trunk_slot_0"), joaat("slotid_trunk_slot_1"),
        joaat("slotid_trunk_slot_2"), joaat("slotid_trunk_slot_3"),
        joaat("slotid_trunk_slot_4"), joaat("slotid_trunk_slot_5"),
        joaat("slotid_trunk_slot_6"), joaat("slotid_trunk_slot_7"),
        joaat("slotid_trunk_slot_8"), joaat("slotid_trunk_slot_9"),
        joaat("slotid_trunk_slot_10"), joaat("slotid_trunk_slot_11"),
        joaat("slotid_trunk_slot_12"), joaat("slotid_trunk_slot_13"),
        joaat("slotid_trunk_slot_14"), joaat("slotid_trunk_slot_15"),
    };
    for (const auto candidate : stashSlots) if (slot == candidate) return true;
    return false;
}

bool collectStashEntries(const Trunk& trunk, StashEntries& entries) {
    // The stash has up to 16 bag positions. Allow room for other trunk
    // children as well, but refuse an unexpectedly large or inconsistent tree.
    if (trunk.children > 64) return false;
    alignas(16) EntityRef parent = scriptGuid(trunk.guid);
    for (unsigned index = 0; index < trunk.children; ++index) {
        alignas(16) unsigned char item[64]{};
        nativeInit(kGetInventoryChild);
        nativePush(static_cast<uint32_t>(trunk.inventory));
        nativePush(reinterpret_cast<uintptr_t>(&parent));
        nativePush(index);
        nativePush(reinterpret_cast<uintptr_t>(item));
        const auto* result = nativeCall();
        if (!result || !(result[0] & 0xFF)) return false;
        EntityRef guid{}, itemParent{};
        uint32_t slot = 0;
        std::memcpy(&guid, item, sizeof guid);
        std::memcpy(&itemParent, item + 0x14, sizeof itemParent);
        std::memcpy(&slot, item + 0x24, sizeof slot);
        if ((!guid.a && !guid.b) || !same(itemParent, parent) || same(guid, parent)) return false;
        if (!isStashSlot(slot)) continue;
        for (unsigned i = 0; i < entries.count; ++i) if (same(guid, entries.items[i])) return false;
        if (entries.count == entries.items.size()) return false;
        entries.items[entries.count++] = guid;
    }
    return true;
}

bool sameEntries(const StashEntries& first, const StashEntries& second) {
    if (first.count != second.count) return false;
    for (unsigned i = 0; i < first.count; ++i) {
        if (!same(first.items[i], second.items[i])) return false;
    }
    return true;
}

template<typename T>
T& field(void* object, size_t offset) {
    return *reinterpret_cast<T*>(static_cast<unsigned char*>(object) + offset);
}

bool bind() {
    HMODULE hook = GetModuleHandleW(L"ViceHook.dll");
    if (!hook) return false;
    auto gameBase = reinterpret_cast<uintptr_t (*)()>(GetProcAddress(hook, "getGameBase"));
    auto gameBuild = reinterpret_cast<int (*)()>(GetProcAddress(hook, "getGameVersion"));
    nativeInit = reinterpret_cast<decltype(nativeInit)>(GetProcAddress(hook, "nativeInit"));
    nativePush = reinterpret_cast<decltype(nativePush)>(GetProcAddress(hook, "nativePush64"));
    nativeCall = reinterpret_cast<decltype(nativeCall)>(GetProcAddress(hook, "nativeCall"));
    nativeExists = reinterpret_cast<decltype(nativeExists)>(GetProcAddress(hook, "nativeExists"));
    if (!gameBase || !gameBuild || !nativeInit || !nativePush || !nativeCall || !nativeExists ||
        gameBuild() != kBuild || !nativeExists(kPlayerPed) || !nativeExists(kVehicleUsing)) return false;
    base = gameBase();
    if (!base) return false;

    constexpr unsigned char vehicleCode[] = {0x56,0x48,0x83,0xEC,0x20,0xE8,0x76,0x22,0x70,0xFF};
    constexpr unsigned char trunkCode[] = {
        0x56,0x57,0x48,0x83,0xEC,0x28,0x48,0x89,0xD6,0x48,0x89,0xCF,
        0xC7,0x02,0xFF,0xFF,0xFF,0xFF,0xE8,0x39,0x01,0x00,0x00
    };
    constexpr unsigned char catalogCode[] = {0x56,0x57,0x48,0x83,0xEC,0x28,0x89,0xD6,0x48,0x89,0xCF};
    __try {
        return std::memcmp(reinterpret_cast<void*>(base + kResolveVehicle), vehicleCode, sizeof vehicleCode) == 0 &&
               std::memcmp(reinterpret_cast<void*>(base + kFindTrunk), trunkCode, sizeof trunkCode) == 0 &&
               std::memcmp(reinterpret_cast<void*>(base + kFindDefinition), catalogCode, sizeof catalogCode) == 0 &&
               *reinterpret_cast<const uint32_t*>(base + 0x016A4724) == kTrunkSlot &&
               *reinterpret_cast<const uint32_t*>(base + 0x016A45F8) == kTrunkSlot;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

EntityRef currentVehicle() {
    nativeInit(kPlayerPed);
    auto* value = nativeCall();
    if (!value || (!value[0] && !value[1])) return {};
    EntityRef ped{value[0], value[1]};
    nativeInit(kVehicleUsing);
    nativePush(ped.a);
    nativePush(ped.b);
    nativePush(0);
    value = nativeCall();
    return value ? EntityRef{value[0], value[1]} : EntityRef{};
}

Trunk readTrunk(EntityRef ref, TrunkError& error) {
    error = TrunkError::NoVehicle;
    if (!ref.a && !ref.b) return {};
    __try {
        auto resolve = reinterpret_cast<void* (*)(const EntityRef*)>(base + kResolveVehicle);
        auto find = reinterpret_cast<void* (*)(void*, int32_t*)>(base + kFindTrunk);
        void* vehicle = resolve(&ref);
        error = TrunkError::UnresolvedVehicle;
        if (!vehicle) return {};
        int32_t inventory = -1;
        void* row = find(vehicle, &inventory);
        error = TrunkError::NoTrunk;
        if (!row) return {};
        error = TrunkError::InvalidTrunk;
        if (inventory == -1 || field<uint32_t>(row, kInventorySlot) != kTrunkSlot) return {};
        const auto guid = field<EntityRef>(row, kTrunkGuid);
        if (!guid.a && !guid.b) return {};
        const Trunk trunk{row, field<void*>(row, kDefinitionRef), guid, inventory, field<uint16_t>(row, kChildren)};
        error = TrunkError::None;
        return trunk;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        error = TrunkError::ReadFault;
        return {};
    }
}

bool readCatalog() {
    __try {
        auto lookup = reinterpret_cast<void* (*)(void*, uint32_t)>(base + kFindDefinition);
        auto* owner = *reinterpret_cast<void**>(base + kCatalogOwner);
        auto* catalog = owner ? field<void*>(owner, 0xC80) : nullptr;
        if (!catalog) return false;
        for (auto& size : sizes) {
            size.ref = lookup(catalog, size.item);
            auto* slots = size.ref ? field<void*>(size.ref, 0) : nullptr;
            // The game's capacity routine counts these entries less one.
            if (!slots || field<uint16_t>(slots, 0x20) != size.bags + 1) size.ref = nullptr;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

unsigned capacityOf(void* ref) {
    if (ref) for (const auto& size : sizes) if (size.ref == ref) return size.bags;
    return 0;
}

bool replaceRef(const Trunk& trunk, void* expected, void* replacement) {
    __try {
        return InterlockedCompareExchangePointer(
            &field<void*>(trunk.row, kDefinitionRef), replacement, expected) == expected;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void report(const char* message) {
    api->notify(api->context, message);
    api->log(api->context, 0, message);
}

void report(TrunkError error) {
    switch (error) {
    case TrunkError::NoVehicle: return report("The game returned no current vehicle.");
    case TrunkError::UnresolvedVehicle: return report("Vehicle detected, but its game object could not be resolved.");
    case TrunkError::NoTrunk: return report("Vehicle detected. Neither inventory path returned a stash-bag trunk.");
    case TrunkError::InvalidTrunk: return report("Vehicle detected. The trunk record failed the inventory layout check.");
    case TrunkError::ReadFault: return report("Vehicle or trunk lookup faulted. Capacity was not changed.");
    case TrunkError::None: return;
    }
}

bool restore(bool requireEmpty) {
    if (!change.installed) return true;
    TrunkError error;
    const Trunk live = readTrunk(change.vehicle, error);
    if (!live.row) return false;
    if (live.row != change.original.row || live.inventory != change.original.inventory ||
        !same(live.guid, change.original.guid)) return false;
    if (live.definition != change.installed) {
        if (live.definition != change.original.definition) return false;
    } else {
        if (requireEmpty && live.children) return false;
        if (!replaceRef(live, change.installed, change.original.definition)) return false;
    }
    change = {};
    return true;
}

void inspect(void*) {
    TrunkError error;
    const Trunk live = readTrunk(currentVehicle(), error);
    if (!live.row) return report(error);
    if (!readCatalog()) return report("Trunk catalog unavailable.");
    const unsigned bags = capacityOf(live.definition);
    char message[160];
    if (bags) {
        std::snprintf(message, sizeof message, "Trunk slots: %u. Inventory: %d. Child entries: %u.",
            bags, live.inventory, unsigned(live.children));
    } else {
        std::snprintf(message, sizeof message, "Unknown trunk definition. Inventory: %d. Child entries: %u.",
            live.inventory, unsigned(live.children));
    }
    report(message);
}

void apply(void* user) {
    auto& size = *static_cast<Capacity*>(user);
    const EntityRef vehicle = currentVehicle();
    TrunkError error;
    Trunk live = readTrunk(vehicle, error);
    if (!live.row) return report(error);
    if (live.children) return report("Empty the trunk before changing capacity.");
    if (!readCatalog()) return report("Trunk catalog unavailable.");
    const auto original = change.installed && live.row == change.original.row &&
        same(live.guid, change.original.guid) && live.definition == change.installed
        ? change.original.definition : live.definition;
    const unsigned originalSize = capacityOf(original);
    if (!originalSize || !size.ref) return report("This trunk definition could not be verified.");
    if (size.bags <= originalSize) return report("Choose a capacity above stock or use Restore.");
    if (!restore(true)) return report("Return to the previous car and empty its trunk first.");
    live = readTrunk(vehicle, error);
    if (!live.row || live.children || live.definition != original ||
        !replaceRef(live, original, size.ref)) return report("The trunk changed before the override could apply.");
    change = {vehicle, live, size.ref};
    char message[128];
    std::snprintf(message, sizeof message, "Applied %u-slot runtime definition. Reopen Storage to test.", size.bags);
    report(message);
}

void reset(void*) {
    if (restore(true)) report("Stock trunk definition restored.");
    else report("Restore needs the original car loaded and its trunk empty.");
}

void emptyStashTrunk(void*) {
    const ClearPreview previous = clearPreview;
    clearPreview = {};
    if (!nativeExists(kGetInventoryChild) || !nativeExists(kRemoveInventoryItem))
        return report("Stash trunk removal is unavailable on this build.");
    const EntityRef vehicle = currentVehicle();
    TrunkError error;
    const Trunk live = readTrunk(vehicle, error);
    if (!live.row) return report(error);

    StashEntries entries;
    if (!collectStashEntries(live, entries)) return report("Stash entries could not be verified. Nothing removed.");
    if (!entries.count) return report("Stash bag slots are empty.");
    char message[160];
    if (GetTickCount64() >= previous.expires || !same(vehicle, previous.vehicle) ||
        !same(live.guid, previous.trunk) || live.inventory != previous.inventory ||
        !sameEntries(entries, previous.entries)) {
        clearPreview = {vehicle, live.guid, live.inventory, entries, GetTickCount64() + 8000};
        std::snprintf(message, sizeof message, "Select again within 8 seconds to delete %u stash slot item(s) and their loot.",
            entries.count);
        return report(message);
    }

    for (unsigned i = 0; i < entries.count; ++i) {
        alignas(16) EntityRef guid = entries.items[i];
        nativeInit(kRemoveInventoryItem);
        nativePush(static_cast<uint32_t>(live.inventory));
        nativePush(reinterpret_cast<uintptr_t>(&guid));
        nativeCall();
    }

    const Trunk after = readTrunk(vehicle, error);
    StashEntries remaining;
    if (!after.row || after.inventory != live.inventory || !same(after.guid, live.guid) ||
        !collectStashEntries(after, remaining)) return report("Removal requested. Reopen Storage to verify the result.");
    if (!remaining.count) return report("Stash bag slots are empty.");
    std::snprintf(message, sizeof message, "Removal requested. %u stash slot item(s) still listed. Reopen Storage to check.",
        remaining.count);
    report(message);
}

bool createPage() {
    const Menu page = api->createMenu(api->context, "Trunk Capacity");
    if (!page || !api->addAction(api->context, page, "Inspect current trunk",
        "Read the live trunk's catalog capacity and child count.", inspect, nullptr)) return false;
    for (auto& size : sizes) {
        if (size.bags == 2) continue;
        if (!api->addAction(api->context, page, size.label,
            "Experimental expansion for the car you are sitting in. Empty the trunk first.", apply, &size)) return false;
    }
    return api->addAction(api->context, page, "Restore stock capacity",
        "Empty the modified trunk and leave its car loaded.", reset, nullptr) &&
        api->addAction(api->context, page, "Empty stash trunk (experimental)",
        "Delete items and their loot from the stash bag slots. Select twice to confirm.", emptyStashTrunk, nullptr);
}
}  // namespace

extern "C" __declspec(dllexport) int32_t kerosene_addon_info(AddonInfo* out) {
    if (!out || out->size < sizeof(AddonInfo)) return 2;
    out->major = 1;
    out->minor = 0;
    out->flags = 0;
    strcpy_s(out->id, "local.trunk-capacity");
    strcpy_s(out->name, "Trunk Capacity");
    strcpy_s(out->version, "0.1.3");
    return 0;
}

extern "C" __declspec(dllexport) int32_t kerosene_addon_init(const Api* incoming) {
    if (!incoming || incoming->size < sizeof(Api) || incoming->major != 1) return 5;
    api = incoming;
    if (api->gameBuild != kBuild || !bind()) {
        api->log(api->context, 1, "Game build or trunk fingerprints did not match.");
        api = nullptr;
        return 1;
    }
    return createPage() ? 0 : 1;
}

extern "C" __declspec(dllexport) void kerosene_addon_shutdown() {
    if (api && !restore(false)) api->log(api->context, 1, "Could not restore the original trunk definition.");
    clearPreview = {};
    api = nullptr;
}
