#include "hook.h"
#include "../core/log.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <vector>

#include <sys/mman.h>

namespace wraith {
namespace {
constexpr size_t kJumpSize = 14;
constexpr size_t kSlotSize = 64;
constexpr size_t kPageSize = 4096;
constexpr uintptr_t kNearRange = 0x40000000ULL;
constexpr int kMaxPages = 64;

struct TrampolinePage {
    void* base;
    size_t used;
};

struct Instruction {
    size_t length = 0;
    int disp32_offset = -1;
    bool known = true;
    bool is_return = false;
};

TrampolinePage pages[kMaxPages];
int page_count = 0;
int last_map_error = 0;

void write_jump(uint8_t* destination, uint64_t address) {
    const uint8_t jump[] = {0xFF, 0x25, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(destination, jump, sizeof(jump));
    std::memcpy(destination + sizeof(jump), &address, 8);
}

void set_writable(void* address, bool writable) {
    uintptr_t page = reinterpret_cast<uintptr_t>(address) & ~0xFFFULL;
    int protection = writable ? PROT_READ | PROT_WRITE | PROT_EXEC : PROT_READ | PROT_EXEC;
    mprotect(reinterpret_cast<void*>(page), 0x2000, protection);
}

void* map_page_at(uintptr_t address) {
    void* page = mmap(reinterpret_cast<void*>(address), kPageSize, PROT_READ | PROT_WRITE | PROT_EXEC,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);

    if(page == MAP_FAILED) {
        last_map_error = errno;

        return nullptr;
    }

    return page;
}

std::vector<std::pair<uintptr_t, uintptr_t>> mapped_ranges() {
    std::vector<std::pair<uintptr_t, uintptr_t>> ranges;
    FILE* maps = std::fopen("/proc/self/maps", "r");

    if(!maps) {
        return ranges;
    }

    char line[512];
    unsigned long start = 0;
    unsigned long end = 0;

    while(std::fgets(line, sizeof(line), maps)) {
        if(std::sscanf(line, "%lx-%lx", &start, &end) == 2) {
            ranges.emplace_back(start, end);
        }
    }

    std::fclose(maps);

    return ranges;
}

void* map_page_in_gap(uintptr_t low, uintptr_t high, uintptr_t target) {
    std::vector<std::pair<uintptr_t, uintptr_t>> ranges = mapped_ranges();
    uintptr_t best = 0;
    uintptr_t best_distance = UINTPTR_MAX;

    for(size_t i = 0; i + 1 < ranges.size(); i++) {
        uintptr_t gap_low = std::max<uintptr_t>(ranges[i].second, low);
        uintptr_t gap_high = std::min<uintptr_t>(ranges[i + 1].first, high);

        if(gap_high <= gap_low || gap_high - gap_low < kPageSize) {
            continue;
        }

        uintptr_t address = gap_low < target ? gap_high - kPageSize : gap_low;
        uintptr_t distance = address > target ? address - target : target - address;

        if(distance < best_distance) {
            best = address;
            best_distance = distance;
        }
    }

    return best ? map_page_at(best) : nullptr;
}

void* take_slot_from_existing_page(uintptr_t target) {
    for(int i = 0; i < page_count; i++) {
        int64_t distance = static_cast<int64_t>(reinterpret_cast<uintptr_t>(pages[i].base)) - static_cast<int64_t>(target);
        bool in_range = distance >= -static_cast<int64_t>(kNearRange) && distance <= static_cast<int64_t>(kNearRange);

        if(!in_range || pages[i].used + kSlotSize > kPageSize) {
            continue;
        }

        void* slot = static_cast<uint8_t*>(pages[i].base) + pages[i].used;
        pages[i].used += kSlotSize;

        return slot;
    }

    return nullptr;
}

void* allocate_near_slot(void* target_address) {
    uintptr_t target = reinterpret_cast<uintptr_t>(target_address);
    void* slot = take_slot_from_existing_page(target);

    if(slot || page_count >= kMaxPages) {
        return slot;
    }

    uintptr_t low = target > kNearRange ? target - kNearRange : 0x10000ULL;
    uintptr_t high = target + kNearRange;
    uintptr_t step = 0x100000;
    void* page = map_page_in_gap(low, high, target);

    for(uintptr_t address = (low + step - 1) & ~(step - 1); address < high && !page; address += step) {
        page = map_page_at(address);
    }

    if(!page) {
        return nullptr;
    }

    pages[page_count] = {page, kSlotSize};
    page_count++;

    return page;
}

void* allocate_far_slot() {
    void* page = mmap(nullptr, kPageSize, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    return page == MAP_FAILED ? nullptr : page;
}

size_t skip_modrm(const uint8_t* code, size_t pos) {
    uint8_t modrm = code[pos++];
    uint8_t mod = modrm >> 6;
    uint8_t rm = modrm & 7;
    uint8_t sib = 0;

    if(rm == 4 && mod != 3) {
        sib = code[pos++];
    }

    if(mod == 0 && (rm == 5 || (rm == 4 && (sib & 7) == 5))) {
        pos += 4;
    }

    if(mod == 1) {
        pos += 1;
    }

    if(mod == 2) {
        pos += 4;
    }

    return pos;
}

int rip_disp_offset(const uint8_t* code, size_t modrm_pos) {
    uint8_t modrm = code[modrm_pos];
    bool rip_relative = (modrm >> 6) == 0 && (modrm & 7) == 5;

    return rip_relative ? static_cast<int>(modrm_pos + 1) : -1;
}

bool is_segment_prefix(uint8_t byte) {
    return byte == 0x26 || byte == 0x2E || byte == 0x36 || byte == 0x3E || byte == 0x64 || byte == 0x65;
}

bool is_plain_modrm_op(uint8_t op) {
    switch(op) {
    case 0x89:
    case 0x8B:
    case 0x8D:
    case 0x31:
    case 0x33:
    case 0x85:
    case 0x21:
    case 0x09:
    case 0x29:
    case 0xFF:
    case 0x8F:
        return true;
    default:
        return false;
    }
}

size_t modrm_end(const uint8_t* code, size_t pos, size_t immediate, Instruction& insn) {
    insn.disp32_offset = rip_disp_offset(code, pos + 1);

    return skip_modrm(code, pos + 1) + immediate;
}

size_t decode_opcode(const uint8_t* code, size_t pos, bool rex, Instruction& insn) {
    uint8_t op = code[pos];

    if((op >= 0x50 && op <= 0x5F) || op == 0x90) {
        return pos + 1;
    }

    if(op == 0xC3) {
        insn.is_return = true;

        return pos + 1;
    }

    if(is_plain_modrm_op(op)) {
        return modrm_end(code, pos, 0, insn);
    }

    if(op == 0x83) {
        return modrm_end(code, pos, 1, insn);
    }

    if(op == 0x81 || op == 0xC7) {
        return modrm_end(code, pos, 4, insn);
    }

    if(op == 0xE8 || op == 0xE9) {
        insn.disp32_offset = static_cast<int>(pos + 1);

        return pos + 5;
    }

    if(op == 0xEB || (op >= 0x70 && op <= 0x7F) || (op >= 0xB0 && op <= 0xB7) || op == 0xA8) {
        return pos + 2;
    }

    if(op >= 0xB8 && op <= 0xBF) {
        return pos + 1 + (rex ? 8 : 4);
    }

    if(op == 0xA9) {
        return pos + 5;
    }

    if(op == 0x0F && code[pos + 1] >= 0x80 && code[pos + 1] <= 0x8F) {
        insn.disp32_offset = static_cast<int>(pos + 2);

        return pos + 6;
    }

    if(op == 0x0F) {
        return modrm_end(code, pos + 1, 0, insn);
    }

    insn.known = false;

    return pos + 1;
}

Instruction decode(const uint8_t* code) {
    Instruction insn;
    bool endbr64 = code[0] == 0xF3 && code[1] == 0x0F && code[2] == 0x1E && code[3] == 0xFA;

    if(endbr64) {
        insn.length = 4;

        return insn;
    }

    size_t pos = is_segment_prefix(code[0]) ? 1 : 0;
    bool rex = code[pos] >= 0x40 && code[pos] <= 0x4F;
    pos += rex ? 1 : 0;
    insn.length = decode_opcode(code, pos, rex, insn);

    return insn;
}

size_t find_boundary(const uint8_t* code, size_t min_length) {
    size_t pos = 0;

    while(pos < min_length && pos < 32) {
        Instruction insn = decode(code + pos);

        if(insn.is_return) {
            break;
        }

        if(!insn.known) {
            wraith_log << "[Wraith] Hook: unknown opcode at offset " << pos << std::endl;

            return 0;
        }

        pos += insn.length;
    }

    return pos;
}

bool relocate_rip_relative(const uint8_t* original, uint8_t* trampoline, size_t total) {
    for(size_t pos = 0; pos < total;) {
        Instruction insn = decode(original + pos);
        size_t disp_pos = pos + insn.disp32_offset;
        pos += insn.length;

        if(insn.disp32_offset < 0) {
            continue;
        }

        int32_t old_disp = 0;
        std::memcpy(&old_disp, original + disp_pos, 4);

        int64_t absolute = static_cast<int64_t>(reinterpret_cast<uintptr_t>(original) + pos) + old_disp;
        int64_t new_disp = absolute - static_cast<int64_t>(reinterpret_cast<uintptr_t>(trampoline) + pos);

        if(new_disp < INT32_MIN || new_disp > INT32_MAX) {
            wraith_log << "[Wraith] Hook: RIP-relative relocation overflow" << std::endl;

            return false;
        }

        int32_t fixed_disp = static_cast<int32_t>(new_disp);
        std::memcpy(trampoline + disp_pos, &fixed_disp, 4);
    }

    return true;
}
}

InlineHook::~InlineHook() {
    remove();
}

bool InlineHook::install(void* target, void* detour) {
    if(installed) {
        return false;
    }

    auto* target_bytes = static_cast<uint8_t*>(target);
    stolen_size = find_boundary(target_bytes, kJumpSize);

    if(stolen_size < kJumpSize) {
        wraith_log << "[Wraith] Hook: couldn't find a safe instruction boundary" << std::endl;

        return false;
    }

    trampoline = allocate_near_slot(target);

    if(!trampoline) {
        wraith_log << "[Wraith] Hook: no near trampoline (pages=" << page_count << " errno=" << last_map_error << "), using a far one" << std::endl;
        trampoline = allocate_far_slot();
    }

    if(!trampoline) {
        wraith_log << "[Wraith] Hook: could not allocate a trampoline" << std::endl;

        return false;
    }

    auto* trampoline_bytes = static_cast<uint8_t*>(trampoline);
    std::memcpy(trampoline_bytes, target, stolen_size);

    if(!relocate_rip_relative(target_bytes, trampoline_bytes, stolen_size)) {
        trampoline = nullptr;

        return false;
    }

    write_jump(trampoline_bytes + stolen_size, reinterpret_cast<uint64_t>(target) + stolen_size);
    std::memcpy(saved_bytes, target, stolen_size);

    set_writable(target, true);
    write_jump(target_bytes, reinterpret_cast<uint64_t>(detour));
    std::memset(target_bytes + kJumpSize, 0x90, stolen_size - kJumpSize);
    set_writable(target, false);

    target_function = target;
    installed = true;
    wraith_log << "[Wraith] Hook installed at " << target << ", stole " << stolen_size << " bytes" << std::endl;

    return true;
}

void InlineHook::remove() {
    if(!installed || !target_function) {
        return;
    }

    set_writable(target_function, true);
    std::memcpy(target_function, saved_bytes, stolen_size);
    set_writable(target_function, false);

    target_function = nullptr;
    trampoline = nullptr;
    stolen_size = 0;
    std::memset(saved_bytes, 0, sizeof(saved_bytes));
    installed = false;
}
}
