#include "exec/elf64.h"
#include "proc/process.h"

namespace {

constexpr uint64_t kPageSize = 4096;
constexpr uint64_t kUserBase = 0x0000000100000000ull;
constexpr uint64_t kUserLimit = 0x0000008000000000ull;
constexpr uint16_t kEtExec = 2;
constexpr uint16_t kEmX8664 = 62;
constexpr uint32_t kPtLoad = 1;
constexpr uint32_t kPtInterp = 3;
constexpr uint32_t kPtDynamic = 2;

struct Elf64Header {
    uint8_t ident[16];
    uint16_t type;
    uint16_t machine;
    uint32_t version;
    uint64_t entry;
    uint64_t program_header_offset;
    uint64_t section_header_offset;
    uint32_t flags;
    uint16_t header_size;
    uint16_t program_header_entry_size;
    uint16_t program_header_count;
    uint16_t section_header_entry_size;
    uint16_t section_header_count;
    uint16_t section_name_index;
};

struct Elf64ProgramHeader {
    uint32_t type;
    uint32_t flags;
    uint64_t offset;
    uint64_t virtual_address;
    uint64_t physical_address;
    uint64_t file_size;
    uint64_t memory_size;
    uint64_t alignment;
};

static_assert(sizeof(Elf64Header) == 64);
static_assert(sizeof(Elf64ProgramHeader) == 56);

bool range_inside(uint64_t offset, uint64_t length, uint64_t total) {
    return offset <= total && length <= total - offset;
}

bool power_of_two(uint64_t value) {
    return value && !(value & (value - 1));
}

bool overlaps(uint64_t a_start, uint64_t a_end,
              uint64_t b_start, uint64_t b_end) {
    return a_start < b_end && b_start < a_end;
}

int validate_and_plan(const uint8_t *image, uint64_t image_size,
                      Elf64Header &header,
                      dnl_elf64_load_segment_t *segments,
                      uint32_t &segment_count) {
    if (!image || image_size < sizeof(Elf64Header))
        return -1;

    const auto *h = reinterpret_cast<const Elf64Header *>(image);
    if (h->ident[0] != 0x7f || h->ident[1] != 'E' ||
        h->ident[2] != 'L' || h->ident[3] != 'F' ||
        h->ident[4] != 2 || h->ident[5] != 1 || h->ident[6] != 1 ||
        h->type != kEtExec || h->machine != kEmX8664 || h->version != 1 ||
        h->header_size != sizeof(Elf64Header) ||
        h->program_header_entry_size != sizeof(Elf64ProgramHeader) ||
        !h->program_header_count ||
        h->program_header_count > 64 ||
        (h->program_header_offset & 7u) ||
        !range_inside(h->program_header_offset,
                      static_cast<uint64_t>(h->program_header_count) *
                          sizeof(Elf64ProgramHeader),
                      image_size))
        return -1;

    header = *h;
    segment_count = 0;
    uint64_t total_pages = 0;
    bool entry_is_executable = false;

    for (uint16_t i = 0; i < h->program_header_count; ++i) {
        const uint64_t offset = h->program_header_offset +
            static_cast<uint64_t>(i) * sizeof(Elf64ProgramHeader);
        const auto *ph = reinterpret_cast<const Elf64ProgramHeader *>(image + offset);

        if (ph->type == kPtInterp || ph->type == kPtDynamic)
            return -1; // No interpreter, dynamic linker, or relocations yet.
        if (ph->type != kPtLoad)
            continue;
        if (segment_count == DNL_ELF64_MAX_LOAD_SEGMENTS ||
            !ph->memory_size || ph->file_size > ph->memory_size ||
            !range_inside(ph->offset, ph->file_size, image_size) ||
            ph->virtual_address < kUserBase ||
            ph->virtual_address >= kUserLimit ||
            ph->memory_size > kUserLimit - ph->virtual_address ||
            (ph->flags & ~(DNL_ELF64_PF_R | DNL_ELF64_PF_W | DNL_ELF64_PF_X)) ||
            ((ph->flags & (DNL_ELF64_PF_W | DNL_ELF64_PF_X)) ==
             (DNL_ELF64_PF_W | DNL_ELF64_PF_X)) ||
            (ph->alignment > 1 &&
             (!power_of_two(ph->alignment) ||
              (ph->virtual_address & (ph->alignment - 1)) !=
                  (ph->offset & (ph->alignment - 1)))) ||
            ((ph->virtual_address & (kPageSize - 1)) !=
             (ph->offset & (kPageSize - 1))))
            return -1;

        const uint64_t end = ph->virtual_address + ph->memory_size;
        const uint64_t page_start = ph->virtual_address & ~(kPageSize - 1);
        const uint64_t page_end = (end + kPageSize - 1) & ~(kPageSize - 1);
        if (page_end < end)
            return -1;
        const uint64_t page_count = (page_end - page_start) / kPageSize;
        if (page_count > 4096u - total_pages)
            return -1; // Bound a single image to 16 MiB of mapped segments.
        total_pages += page_count;

        for (uint32_t j = 0; j < segment_count; ++j) {
            const auto &old = segments[j];
            const uint64_t old_end = old.virtual_address + old.memory_size;
            const uint64_t old_page_start = old.virtual_address & ~(kPageSize - 1);
            const uint64_t old_page_end = (old_end + kPageSize - 1) & ~(kPageSize - 1);
            if (overlaps(page_start, page_end, old_page_start, old_page_end))
                return -1; // Page-granular permissions require disjoint mappings.
        }

        segments[segment_count++] = {
            ph->virtual_address, ph->offset, ph->file_size,
            ph->memory_size, ph->flags, 0
        };
        if ((ph->flags & DNL_ELF64_PF_X) &&
            h->entry >= ph->virtual_address &&
            h->entry < ph->virtual_address + ph->file_size)
            entry_is_executable = true;
    }

    if (!segment_count || !entry_is_executable ||
        h->entry < kUserBase || h->entry >= kUserLimit)
        return -1;
    return 0;
}

} // namespace


extern "C" int elf64_parse_image(const uint8_t *image, uint64_t image_size,
                                  dnl_elf64_load_segment_t *segments,
                                  uint32_t *segment_count,
                                  uint64_t *entry_out) {
    if (!segments || !segment_count || !entry_out)
        return -1;
    Elf64Header header{};
    uint32_t count = 0;
    if (validate_and_plan(image, image_size, header, segments, count) != 0)
        return -1;
    *segment_count = count;
    *entry_out = header.entry;
    return 0;
}

extern "C" int elf64_load_process(uint64_t parent_pid, const uint8_t *image,
                                   uint64_t image_size, uint8_t priority,
                                   uint64_t *pid_out) {
    Elf64Header header{};
    dnl_elf64_load_segment_t segments[DNL_ELF64_MAX_LOAD_SEGMENTS]{};
    uint32_t count = 0;
    if (!pid_out ||
        validate_and_plan(image, image_size, header, segments, count) != 0)
        return -1;
    return process_create_user_elf(parent_pid, image, image_size,
                                   segments, count, header.entry,
                                   priority, pid_out);
}
