
#include "mem_region.h"

#include <array>
#include <cstring>
#include <vector>

#include "common/common_types.h"
#include "core/core.h"
#include "core/memory.h"
#include "jni_common.h"

// Search types
static constexpr u32 SEARCH_TYPE_SPECIFIED_VALUE = 0;
static constexpr u32 SEARCH_TYPE_UNKNOWN_SEARCH = 1;

// Value types
static constexpr u32 VALUE_TYPE_FOUR_BYTES = 0;
static constexpr u32 VALUE_TYPE_TWO_BYTES = 1;
static constexpr u32 VALUE_TYPE_ONE_BYTE = 2;

// Scan types
static constexpr u32 SCAN_TYPE_EQUAL_TO = 0;
static constexpr u32 SCAN_TYPE_NOT_EQUAL_TO = 1;
static constexpr u32 SCAN_TYPE_BIGGER_THAN = 2;
static constexpr u32 SCAN_TYPE_BIGGER_OR_EQUAL = 3;
static constexpr u32 SCAN_TYPE_SMALLER_THAN = 4;
static constexpr u32 SCAN_TYPE_SMALLER_OR_EQUAL = 5;

static bool EqualTo(u32 a, u32 b) { return a == b; }
static bool NotEqualTo(u32 a, u32 b) { return a != b; }
static bool BiggerThan(u32 a, u32 b) { return a > b; }
static bool BiggerOrEqual(u32 a, u32 b) { return a >= b; }
static bool SmallerThan(u32 a, u32 b) { return a < b; }
static bool SmallerOrEqual(u32 a, u32 b) { return a <= b; }

using ScanHandler = bool (*)(u32, u32);

static constexpr std::array<ScanHandler, 6> scan_handlers = {
    EqualTo,
    NotEqualTo,
    BiggerThan,
    BiggerOrEqual,
    SmallerThan,
    SmallerOrEqual
};

struct SearchSession {
    bool initialized = false;
    bool snapshot_initialized = false;

    u32 start_addr = 0;
    u32 stop_addr = 0;
    u32 value_type = 0;
    u32 search_type = 0;
    u32 scan_type = 0;
    u32 value = 0;

    std::vector<u32> results;

    std::array<u8*, Memory::PAGE_TABLE_NUM_ENTRIES> pointers{};

    void reset() {
        initialized = false;
        snapshot_initialized = false;

        start_addr = 0;
        stop_addr = 0;
        value_type = 0;
        search_type = 0;
        scan_type = 0;
        value = 0;

        results.clear();

        for (auto& pointer : pointers) {
            delete[] pointer;
            pointer = nullptr;
        }
    }

    ~SearchSession() {
        reset();
    }
};

static SearchSession g_search_session{};

static bool IsValidSearch(u32 value_type, u32 search_type, u32 scan_type) {
    return value_type <= VALUE_TYPE_ONE_BYTE &&
           search_type <= SEARCH_TYPE_UNKNOWN_SEARCH &&
           scan_type < scan_handlers.size();
}

template <typename T>
static u32 ReadValue(const u8* pointer) {
    T value{};
    std::memcpy(&value, pointer, sizeof(T));
    return static_cast<u32>(value);
}

template <typename T>
static void SearchSpecifiedValue(SearchSession& session) {
    Core::System& system = Core::System::GetInstance();

    auto* page_table = system.Memory().GetCurrentPageTable();

    if (page_table == nullptr)
        return;

    const u64 start = session.start_addr;
    const u64 stop = session.stop_addr;

    for (u64 address = start; address <= stop; address += sizeof(T)) {
        const u32 page_index = static_cast<u32>(address >> Memory::PAGE_BITS);
        const u32 page_offset = static_cast<u32>(address & Memory::PAGE_MASK);

        if (page_index >= page_table->pointers.size())
            break;

        const u8* page = page_table->pointers[page_index];

        if (page == nullptr)
            continue;

        if (page_offset + sizeof(T) > Memory::PAGE_SIZE)
            continue;

        const u32 current = ReadValue<T>(page + page_offset);

        if (scan_handlers[session.scan_type](current, session.value)) {
            session.results.push_back(static_cast<u32>(address));
            session.results.push_back(current);
        }
    }
}

template <typename T>
static void FilterExistingResults(
    const SearchSession& session,
    std::vector<u32>& output
) {
    Core::System& system = Core::System::GetInstance();

    auto* page_table = system.Memory().GetCurrentPageTable();

    if (page_table == nullptr)
        return;

    for (size_t i = 0; i + 1 < session.results.size(); i += 2) {
        const u32 address = session.results[i];

        if (address < session.start_addr || address > session.stop_addr)
            continue;

        const u32 page_index = address >> Memory::PAGE_BITS;
        const u32 page_offset = address & Memory::PAGE_MASK;

        if (page_index >= page_table->pointers.size())
            continue;

        const u8* page = page_table->pointers[page_index];

        if (page == nullptr || page_offset + sizeof(T) > Memory::PAGE_SIZE)
            continue;

        const u32 current = ReadValue<T>(page + page_offset);

        if (scan_handlers[session.scan_type](current, session.value)) {
            output.push_back(address);
            output.push_back(current);
        }
    }
}

template <typename T>
static void CaptureUnknownSearchSnapshot(SearchSession& session) {
    Core::System& system = Core::System::GetInstance();

    auto* page_table = system.Memory().GetCurrentPageTable();

    if (page_table == nullptr)
        return;

    const u32 first_page = session.start_addr >> Memory::PAGE_BITS;
    const u32 last_page = session.stop_addr >> Memory::PAGE_BITS;

    for (u32 i = first_page; i <= last_page; ++i) {
        if (i >= page_table->pointers.size())
            break;

        const u8* source = page_table->pointers[i];

        if (source == nullptr)
            continue;

        if (session.pointers[i] == nullptr) {
            session.pointers[i] = new u8[Memory::PAGE_SIZE];
        }

        std::memcpy(session.pointers[i], source, Memory::PAGE_SIZE);
    }

    session.snapshot_initialized = true;
}

template <typename T>
static void CompareUnknownSearchSnapshot(
    SearchSession& session,
    std::vector<u32>& output
) {
    Core::System& system = Core::System::GetInstance();

    auto* page_table = system.Memory().GetCurrentPageTable();

    if (page_table == nullptr)
        return;

    const u64 start = session.start_addr;
    const u64 stop = session.stop_addr;

    for (u64 address = start; address <= stop; address += sizeof(T)) {
        const u32 page_index = static_cast<u32>(address >> Memory::PAGE_BITS);
        const u32 page_offset = static_cast<u32>(address & Memory::PAGE_MASK);

        if (page_index >= page_table->pointers.size())
            break;

        const u8* current_page = page_table->pointers[page_index];
        const u8* old_page = session.pointers[page_index];

        if (current_page == nullptr || old_page == nullptr)
            continue;

        if (page_offset + sizeof(T) > Memory::PAGE_SIZE)
            continue;

        const u32 current = ReadValue<T>(current_page + page_offset);
        const u32 previous = ReadValue<T>(old_page + page_offset);

        if (scan_handlers[session.scan_type](current, previous)) {
            output.push_back(static_cast<u32>(address));
            output.push_back(current);
        }
    }

    // Refresh the baseline after each unknown-value comparison.
    const u32 first_page = session.start_addr >> Memory::PAGE_BITS;
    const u32 last_page = session.stop_addr >> Memory::PAGE_BITS;

    for (u32 i = first_page; i <= last_page; ++i) {
        if (i >= page_table->pointers.size())
            break;

        const u8* source = page_table->pointers[i];

        if (source != nullptr && session.pointers[i] != nullptr) {
            std::memcpy(session.pointers[i], source, Memory::PAGE_SIZE);
        }
    }
}

template <typename T>
static void RunSpecifiedSearch(SearchSession& session) {
    if (!session.initialized) {
        SearchSpecifiedValue<T>(session);
        session.initialized = true;
        return;
    }

    std::vector<u32> filtered;

    FilterExistingResults<T>(session, filtered);

    session.results.swap(filtered);
}

template <typename T>
static void RunUnknownSearch(SearchSession& session) {
    if (!session.snapshot_initialized) {
        CaptureUnknownSearchSnapshot<T>(session);
        return;
    }

    std::vector<u32> compared;

    if (session.results.empty()) {
        CompareUnknownSearchSnapshot<T>(session, compared);
    } else {
        FilterExistingResults<T>(session, compared);
    }

    session.results.swap(compared);
}

jintArray searchMemoryRegion(
    u32 start_addr,
    u32 stop_addr,
    u32 value_type,
    u32 search_type,
    u32 scan_type,
    u32 value
) {
    SearchSession& session = g_search_session;

    if (start_addr > stop_addr ||
        !IsValidSearch(value_type, search_type, scan_type)) {
        return JniHelper::Wrap(std::vector<u32>{});
    }

    if (session.search_type != search_type ||
        session.value_type != value_type ||
        session.start_addr > start_addr ||
        session.stop_addr < stop_addr) {
        session.reset();
    }

    session.start_addr = start_addr;
    session.stop_addr = stop_addr;
    session.value_type = value_type;
    session.search_type = search_type;
    session.scan_type = scan_type;
    session.value = value;

    if (search_type == SEARCH_TYPE_SPECIFIED_VALUE) {
        switch (value_type) {
        case VALUE_TYPE_FOUR_BYTES:
            RunSpecifiedSearch<u32>(session);
            break;

        case VALUE_TYPE_TWO_BYTES:
            RunSpecifiedSearch<u16>(session);
            break;

        case VALUE_TYPE_ONE_BYTE:
            RunSpecifiedSearch<u8>(session);
            break;
        }
    } else {
        switch (value_type) {
        case VALUE_TYPE_FOUR_BYTES:
            RunUnknownSearch<u32>(session);
            break;

        case VALUE_TYPE_TWO_BYTES:
            RunUnknownSearch<u16>(session);
            break;

        case VALUE_TYPE_ONE_BYTE:
            RunUnknownSearch<u8>(session);
            break;
        }
    }

    return JniHelper::Wrap(session.results);
}

jintArray getSearchResults() {
    return JniHelper::Wrap(g_search_session.results);
}

void resetSearchResults() {
    g_search_session.reset();
}
