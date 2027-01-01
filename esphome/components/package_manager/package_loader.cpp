#include "package_loader.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include "module_abi.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_mmu_map.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

extern "C" __attribute__((weak)) uintptr_t component_as_lib_find_symbol(const char *name);
extern "C" int __cxa_atexit(void (*fn)(void *), void *arg, void *dso);

namespace esphome::package_manager {

static const char *const TAG = "package_manager.loader";
static constexpr uintptr_t DATA_WINDOW = 0x00800000;
static constexpr uintptr_t CODE_WINDOWS = 0x4B000000;
static constexpr uintptr_t PAGE = 0x10000;
static constexpr uint32_t LINE = 128;
static constexpr uint32_t CODE_CAPS = MMU_MEM_CAP_EXEC | MMU_MEM_CAP_READ | MMU_MEM_CAP_32BIT;
static constexpr uint32_t DATA_CAPS = MMU_MEM_CAP_READ | MMU_MEM_CAP_WRITE | MMU_MEM_CAP_8BIT | MMU_MEM_CAP_32BIT;
static constexpr uint16_t EM_RISCV = 243;
static constexpr uint16_t ET_EXEC = 2;
static constexpr uint16_t ET_DYN = 3;
static constexpr uint32_t PT_LOAD = 1;
static constexpr uint32_t PF_X = 1;
static constexpr uint32_t PF_W = 2;
static constexpr uint32_t PT_DYNAMIC = 2;
static constexpr int32_t DT_NULL = 0;
static constexpr int32_t DT_PLTRELSZ = 2;
static constexpr int32_t DT_HASH = 4;
static constexpr int32_t DT_STRTAB = 5;
static constexpr int32_t DT_SYMTAB = 6;
static constexpr int32_t DT_RELA = 7;
static constexpr int32_t DT_RELASZ = 8;
static constexpr int32_t DT_INIT = 12;
static constexpr int32_t DT_FINI = 13;
static constexpr int32_t DT_TEXTREL = 22;
static constexpr int32_t DT_JMPREL = 23;
static constexpr int32_t DT_INIT_ARRAY = 25;
static constexpr int32_t DT_FINI_ARRAY = 26;
static constexpr int32_t DT_INIT_ARRAYSZ = 27;
static constexpr int32_t DT_FINI_ARRAYSZ = 28;
static constexpr int32_t DT_RELR = 36;
static constexpr uint32_t R_RISCV_NONE = 0;
static constexpr uint32_t R_RISCV_32 = 1;
static constexpr uint32_t R_RISCV_RELATIVE = 3;
static constexpr uint32_t R_RISCV_JUMP_SLOT = 5;
static constexpr uint8_t STB_WEAK = 2;
static constexpr uint16_t SHN_ABS = 0xFFF1;

struct ElfSym {
  uint32_t name;
  uint32_t value;
  uint32_t size;
  uint8_t info;
  uint8_t other;
  uint16_t shndx;
};

struct ElfRela {
  uint32_t offset;
  uint32_t info;
  int32_t addend;
};

static LoadedPackage *loaded_head = nullptr;

static bool ranges_clash(uintptr_t a, uintptr_t a_end, uintptr_t b, uintptr_t b_end) {
  return a < a_end && b < b_end && a < b_end && b < a_end;
}

static void drop_data_lines(uintptr_t base, uint32_t data_start, uint32_t data_end) {
  if (data_end <= data_start || data_start >= DATA_WINDOW)
    return;
  esp_cache_msync(reinterpret_cast<void *>(base + data_start), ((data_end + LINE - 1) & ~(LINE - 1)) - data_start,
                  ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
}

template<typename T> static T read_at(const uint8_t *base, size_t offset) {
  T value;
  std::memcpy(&value, base + offset, sizeof(T));
  return value;
}

static uint32_t elf_hash(const char *name) {
  uint32_t h = 0;
  for (const auto *p = reinterpret_cast<const uint8_t *>(name); *p != 0; p++) {
    h = (h << 4) + *p;
    const uint32_t g = h & 0xf0000000;
    if (g != 0)
      h ^= g >> 24;
    h &= ~g;
  }
  return h;
}

bool LoadedPackage::owns(const void *address) const {
  const auto value = reinterpret_cast<uintptr_t>(address);
  return this->ok() && value >= this->base_ + this->data_start_ && value < this->base_ + this->data_end_;
}

bool LoadedPackage::runs(const void *address) const {
  const auto value = reinterpret_cast<uintptr_t>(address);
  return this->ok() && value >= this->base_ && value < this->base_ + this->code_bytes_;
}

void *LoadedPackage::symbol(const char *name) const {
  if (this->ok() && this->window_ != nullptr) {
    if (std::strcmp(name, "module_init") == 0)
      return reinterpret_cast<void *>(this->window_->init);
    if (std::strcmp(name, "module_stop") == 0)
      return reinterpret_cast<void *>(this->window_->stop);
    if (std::strcmp(name, "module_deinit") == 0)
      return reinterpret_cast<void *>(this->window_->deinit);
    for (uint32_t i = 0; i < this->window_->export_count; i++) {
      if (std::strcmp(this->window_->exports[i].name, name) == 0)
        return this->window_->exports[i].address;
    }
    return nullptr;
  }
  if (!this->ok() || this->symtab_ == nullptr)
    return nullptr;
  auto match = [this, name](uint32_t index) -> void * {
    ElfSym sym;
    std::memcpy(&sym, this->symtab_ + index * sizeof(ElfSym), sizeof(sym));
    if (sym.shndx == 0 || std::strcmp(this->strtab_ + sym.name, name) != 0)
      return nullptr;
    return reinterpret_cast<void *>(this->base_ + sym.value);
  };
  if (this->hash_ != nullptr && this->hash_[0] != 0) {
    const uint32_t buckets = this->hash_[0];
    const uint32_t *chain = this->hash_ + 2 + buckets;
    for (uint32_t i = this->hash_[2 + elf_hash(name) % buckets]; i != 0; i = chain[i]) {
      if (void *found = match(i))
        return found;
    }
    return nullptr;
  }
  for (uint32_t i = 1; i < this->symbols_; i++) {
    if (void *found = match(i))
      return found;
  }
  return nullptr;
}

bool PackageLoader::fail_(const char *error) {
  this->error_ = error;
  return false;
}

PackageLoader::DataPage *PackageLoader::page_(uintptr_t vaddr) {
  for (uint16_t i = 0; i < this->page_count_; i++) {
    if (this->pages_[i].vaddr == vaddr)
      return &this->pages_[i];
  }
  return nullptr;
}

void *PackageLoader::take_page_() {
  for (uint16_t i = 0; i < this->run_count_; i++) {
    PageRun &run = this->runs_[i];
    for (uint8_t slot = 0; slot < run.pages; slot++) {
      if ((run.used & (1U << slot)) == 0) {
        run.used |= static_cast<uint16_t>(1U << slot);
        return run.memory + slot * PAGE;
      }
    }
  }
  if (this->run_count_ == this->run_capacity_) {
    const uint16_t capacity = this->run_capacity_ == 0 ? 8 : this->run_capacity_ * 2;
    RAMAllocator<PageRun> allocator(RAMAllocator<PageRun>::ALLOC_EXTERNAL);
    PageRun *grown = allocator.allocate(capacity);
    if (grown == nullptr)
      return nullptr;
    if (this->runs_ != nullptr) {
      std::memcpy(grown, this->runs_, this->run_count_ * sizeof(PageRun));
      allocator.deallocate(this->runs_, this->run_capacity_);
    }
    this->runs_ = grown;
    this->run_capacity_ = capacity;
  }
  for (uint8_t pages = 16; pages != 0; pages /= 2) {
    auto *memory = static_cast<uint8_t *>(
        heap_caps_aligned_alloc(PAGE, static_cast<size_t>(pages) * PAGE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (memory != nullptr) {
      this->runs_[this->run_count_++] = PageRun{memory, 1, pages};
      return memory;
    }
  }
  return nullptr;
}

void PackageLoader::give_page_(void *memory) {
  auto *address = static_cast<uint8_t *>(memory);
  for (uint16_t i = 0; i < this->run_count_; i++) {
    PageRun &run = this->runs_[i];
    if (address < run.memory || address >= run.memory + static_cast<size_t>(run.pages) * PAGE)
      continue;
    run.used &= static_cast<uint16_t>(~(1U << ((address - run.memory) / PAGE)));
    if (run.used == 0) {
      heap_caps_free(run.memory);
      run = this->runs_[--this->run_count_];
      if (this->run_count_ == 0) {
        RAMAllocator<PageRun>(RAMAllocator<PageRun>::ALLOC_EXTERNAL).deallocate(this->runs_, this->run_capacity_);
        this->runs_ = nullptr;
        this->run_capacity_ = 0;
      }
    }
    return;
  }
}

bool PackageLoader::write_code_(uintptr_t base, const uint8_t *image, uint32_t bytes, uint32_t mapped) {
  for (uint32_t done = 0; done < mapped;) {
    const uintptr_t vaddr = base + done;
    const uint32_t offset = vaddr & (PAGE - 1);
    const uint32_t chunk = std::min<uint32_t>(PAGE - offset, mapped - done);
    const DataPage *page = this->page_(vaddr & ~(PAGE - 1));
    if (page == nullptr)
      return false;
    auto *target = static_cast<uint8_t *>(page->memory) + offset;
    const uint32_t copied = done < bytes ? std::min<uint32_t>(chunk, bytes - done) : 0;
    std::memcpy(target, image + done, copied);
    std::memset(target + copied, 0, chunk - copied);
    esp_cache_msync(target, chunk, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    done += chunk;
  }
  esp_cache_msync(reinterpret_cast<void *>(base), mapped, ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST);
  return true;
}

bool PackageLoader::map_pages_(uintptr_t start, uintptr_t end, uint32_t caps) {
  const uintptr_t first = start & ~(PAGE - 1);
  const uintptr_t last = (end + PAGE - 1) & ~(PAGE - 1);
  for (uintptr_t vaddr = first; vaddr < last; vaddr += PAGE) {
    if (DataPage *page = this->page_(vaddr)) {
      page->users++;
      continue;
    }
    if (this->page_count_ == this->page_capacity_) {
      const uint16_t capacity = this->page_capacity_ == 0 ? 8 : this->page_capacity_ * 2;
      RAMAllocator<DataPage> allocator(RAMAllocator<DataPage>::ALLOC_EXTERNAL);
      DataPage *grown = allocator.allocate(capacity);
      if (grown == nullptr) {
        this->unmap_pages_(first, vaddr);
        return this->fail_("no PSRAM for the page table");
      }
      if (this->pages_ != nullptr) {
        std::memcpy(grown, this->pages_, this->page_count_ * sizeof(DataPage));
        allocator.deallocate(this->pages_, this->page_capacity_);
      }
      this->pages_ = grown;
      this->page_capacity_ = capacity;
    }
    void *memory = this->take_page_();
    if (memory == nullptr) {
      this->unmap_pages_(first, vaddr);
      return this->fail_("no PSRAM for the package data");
    }
    esp_cache_msync(memory, PAGE, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    esp_paddr_t paddr = 0;
    mmu_target_t target{};
    void *mapped = nullptr;
    esp_err_t err = esp_mmu_vaddr_to_paddr(memory, &paddr, &target);
    if (err == ESP_OK) {
      err = esp_mmu_map_virt(vaddr, paddr, PAGE, MMU_TARGET_PSRAM0, static_cast<mmu_mem_caps_t>(caps),
                             ESP_MMU_MMAP_FLAG_PADDR_SHARED, &mapped);
    }
    if (err != ESP_OK) {
      this->give_page_(memory);
      this->unmap_pages_(first, vaddr);
      snprintf(this->detail_, sizeof(this->detail_), "mapping data page 0x%08x failed: %s",
               static_cast<unsigned>(vaddr), esp_err_to_name(err));
      return this->fail_(this->detail_);
    }
    this->pages_[this->page_count_++] = DataPage{vaddr, memory, mapped, 1};
  }
  return true;
}

void PackageLoader::unmap_pages_(uintptr_t start, uintptr_t end) {
  const uintptr_t first = start & ~(PAGE - 1);
  const uintptr_t last = (end + PAGE - 1) & ~(PAGE - 1);
  for (uintptr_t vaddr = first; vaddr < last; vaddr += PAGE)
    this->release_page_(vaddr);
}

bool PackageLoader::release_page_(uintptr_t vaddr) {
  DataPage *page = this->page_(vaddr);
  if (page == nullptr || --page->users != 0)
    return false;
  esp_cache_msync(reinterpret_cast<void *>(vaddr), PAGE, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
  esp_mmu_unmap(page->mapped);
  this->give_page_(page->memory);
  *page = this->pages_[--this->page_count_];
  if (this->page_count_ == 0 && this->pages_ != nullptr) {
    RAMAllocator<DataPage>(RAMAllocator<DataPage>::ALLOC_EXTERNAL).deallocate(this->pages_, this->page_capacity_);
    this->pages_ = nullptr;
    this->page_capacity_ = 0;
  }
  return true;
}

uintptr_t PackageLoader::resolve_(const LoadedPackage &pkg, uint32_t index, SymbolLookup lookup, void *ctx) {
  ElfSym sym;
  std::memcpy(&sym, pkg.symtab_ + index * sizeof(ElfSym), sizeof(sym));
  if (sym.shndx == SHN_ABS)
    return sym.value;
  if (sym.shndx != 0)
    return pkg.base_ + sym.value;
  const char *name = pkg.strtab_ + sym.name;
  if (std::strcmp(name, "__cxa_atexit") == 0)
    return reinterpret_cast<uintptr_t>(&PackageLoader::at_exit);
  uintptr_t address = component_as_lib_find_symbol != nullptr ? component_as_lib_find_symbol(name) : 0;
  if (address == 0 && lookup != nullptr)
    address = lookup(name, ctx);
  if (address == 0 && (sym.info >> 4) != STB_WEAK) {
    snprintf(this->detail_, sizeof(this->detail_), "symbol %s not found", name);
    this->error_ = this->detail_;
  }
  return address;
}

bool PackageLoader::relocate_relr_(LoadedPackage &pkg, const uint8_t *image, size_t size, uint32_t table) {
  if (table + sizeof(uint32_t) > size)
    return this->fail_("packed relocations outside the image");
  const uint32_t count = read_at<uint32_t>(image, table);
  if (table + sizeof(uint32_t) * (count + 1) > size)
    return this->fail_("packed relocations outside the image");
  auto apply = [&pkg](uint32_t offset) {
    if (offset < pkg.data_start_ || offset + sizeof(uint32_t) > pkg.data_end_)
      return false;
    uint32_t value;
    std::memcpy(&value, reinterpret_cast<const void *>(pkg.base_ + offset), sizeof(value));
    value += pkg.base_;
    std::memcpy(reinterpret_cast<void *>(pkg.base_ + offset), &value, sizeof(value));
    return true;
  };
  uint32_t where = 0;
  for (uint32_t i = 0; i < count; i++) {
    const uint32_t entry = read_at<uint32_t>(image, table + sizeof(uint32_t) * (i + 1));
    if ((entry & 1) == 0) {
      if (!apply(entry))
        return this->fail_("relocation outside the package data");
      where = entry + sizeof(uint32_t);
      continue;
    }
    for (uint32_t bit = 1; bit < 32; bit++) {
      if (((entry >> bit) & 1) != 0 && !apply(where + (bit - 1) * sizeof(uint32_t)))
        return this->fail_("relocation outside the package data");
    }
    where += 31 * sizeof(uint32_t);
  }
  return true;
}

bool PackageLoader::relocate_(LoadedPackage &pkg, const uint8_t *table, uint32_t bytes, SymbolLookup lookup,
                              void *ctx) {
  for (uint32_t offset = 0; offset + sizeof(ElfRela) <= bytes; offset += sizeof(ElfRela)) {
    const auto rela = read_at<ElfRela>(table, offset);
    const uint32_t type = rela.info & 0xff;
    if (type == R_RISCV_NONE)
      continue;
    if (rela.offset < pkg.data_start_ || rela.offset + sizeof(uint32_t) > pkg.data_end_)
      return this->fail_("relocation outside the package data");
    uint32_t value;
    if (type == R_RISCV_RELATIVE) {
      value = pkg.base_ + rela.addend;
    } else if (type == R_RISCV_32 || type == R_RISCV_JUMP_SLOT) {
      const uint32_t index = rela.info >> 8;
      this->error_ = nullptr;
      const uintptr_t address = index != 0 ? this->resolve_(pkg, index, lookup, ctx) : 0;
      if (this->error_ != nullptr)
        return false;
      value = address + (type == R_RISCV_32 ? rela.addend : 0);
    } else {
      snprintf(this->detail_, sizeof(this->detail_), "relocation type %u not supported", static_cast<unsigned>(type));
      return this->fail_(this->detail_);
    }
    std::memcpy(reinterpret_cast<void *>(pkg.base_ + rela.offset), &value, sizeof(value));
  }
  return true;
}

bool PackageLoader::prepare(const uint8_t *image, size_t size, LoadedPackage &pkg, SymbolLookup lookup, void *ctx) {
  this->error_ = nullptr;
  if (pkg.ok())
    return true;
  if (size < 52 || std::memcmp(image, "\x7f" "ELF", 4) != 0 || image[4] != 1 || image[5] != 1 ||
      read_at<uint16_t>(image, 18) != EM_RISCV)
    return this->fail_("not a RISC-V package");
  if (read_at<uint16_t>(image, 16) == ET_EXEC)
    return this->load_window_(image, size, pkg);
  if (read_at<uint16_t>(image, 16) != ET_DYN)
    return this->fail_("not a RISC-V shared object");
  const uint32_t phoff = read_at<uint32_t>(image, 28);
  const uint16_t phentsize = read_at<uint16_t>(image, 42);
  const uint16_t phnum = read_at<uint16_t>(image, 44);
  if (phentsize < 32 || phoff + static_cast<size_t>(phnum) * phentsize > size)
    return this->fail_("program headers outside the image");
  uint32_t code_bytes = 0;
  uint32_t data_start = UINT32_MAX;
  uint32_t data_end = 0;
  uint32_t dyn_offset = 0;
  uint32_t dyn_bytes = 0;
  uint32_t load_align = 0;
  for (uint16_t i = 0; i < phnum; i++) {
    const uint8_t *ph = image + phoff + i * phentsize;
    const uint32_t type = read_at<uint32_t>(ph, 0);
    const uint32_t offset = read_at<uint32_t>(ph, 4);
    const uint32_t vaddr = read_at<uint32_t>(ph, 8);
    const uint32_t filesz = read_at<uint32_t>(ph, 16);
    const uint32_t memsz = read_at<uint32_t>(ph, 20);
    if (offset + static_cast<size_t>(filesz) > size)
      return this->fail_("segment outside the image");
    if (type == PT_DYNAMIC) {
      dyn_offset = offset;
      dyn_bytes = filesz;
    } else if (type == PT_LOAD && (read_at<uint32_t>(ph, 24) & PF_W)) {
      data_start = std::min(data_start, vaddr);
      data_end = std::max(data_end, vaddr + memsz);
      load_align = std::max(load_align, read_at<uint32_t>(ph, 28));
    } else if (type == PT_LOAD && (offset != vaddr || memsz != filesz)) {
      return this->fail_("code segment is not its file image");
    } else if (type == PT_LOAD) {
      code_bytes = std::max(code_bytes, offset + filesz);
      load_align = std::max(load_align, read_at<uint32_t>(ph, 28));
    }
  }
  if (dyn_bytes == 0)
    return this->fail_("no dynamic section");
  if (data_start == UINT32_MAX)
    data_start = data_end = DATA_WINDOW;
  const uint32_t code_mapped = (code_bytes + LINE - 1) & ~(LINE - 1);
  const uint32_t data_to = data_end > data_start ? (data_end + LINE - 1) & ~(LINE - 1) : data_start;
  const bool behind_code = data_end > data_start && data_start < DATA_WINDOW;
  if (code_bytes == 0 || code_bytes > DATA_WINDOW || data_to > 2 * DATA_WINDOW ||
      (behind_code && (data_start < code_mapped || data_start % LINE != 0)))
    return this->fail_("package does not fit a code window");
  const uintptr_t align = std::clamp<uint32_t>(load_align, LINE, PAGE);
  const uintptr_t limit = CODE_WINDOWS + 2 * DATA_WINDOW;
  uintptr_t base = CODE_WINDOWS;
  for (bool moved = true; moved && base < limit;) {
    moved = false;
    for (const LoadedPackage *other = loaded_head; other != nullptr && !moved; other = other->next_) {
      if (other->span_ == 0)
        continue;
      const uintptr_t taken[2][2] = {
          {other->base_, other->base_ + other->code_bytes_},
          {other->base_ + other->data_start_,
           other->data_end_ > other->data_start_ ? other->base_ + ((other->data_end_ + LINE - 1) & ~(LINE - 1))
                                                 : other->base_ + other->data_start_}};
      for (const auto &range : taken) {
        uintptr_t next = 0;
        if (ranges_clash(base, base + code_mapped, range[0], range[1])) {
          next = range[1];
        } else if (ranges_clash(base + data_start, base + data_to, range[0], range[1])) {
          next = range[1] - data_start;
        }
        if (next != 0) {
          base = (next + align - 1) & ~(align - 1);
          moved = true;
          break;
        }
      }
    }
  }
  if (base + std::max<uint32_t>(code_mapped, data_to) > limit)
    return this->fail_("no free code window");
  if (!this->map_pages_(base, base + code_mapped, CODE_CAPS))
    return false;
  if (!this->write_code_(base, image, code_bytes, code_mapped)) {
    this->unmap_pages_(base, base + code_mapped);
    return this->fail_("package code page missing");
  }
  if (data_end > data_start &&
      !this->map_pages_(base + data_start, base + data_end, behind_code ? CODE_CAPS : DATA_CAPS)) {
    this->unmap_pages_(base, base + code_mapped);
    return false;
  }
  pkg.base_ = base;
  pkg.span_ = code_mapped;
  pkg.image_ = image;
  pkg.data_start_ = data_start;
  pkg.data_end_ = data_end;
  pkg.code_pages_ = code_mapped;
  pkg.code_bytes_ = code_mapped;
  for (uint16_t i = 0; i < phnum; i++) {
    const uint8_t *ph = image + phoff + i * phentsize;
    const uint32_t vaddr = read_at<uint32_t>(ph, 8);
    if (read_at<uint32_t>(ph, 0) != PT_LOAD || !(read_at<uint32_t>(ph, 24) & PF_W))
      continue;
    const uint32_t filesz = read_at<uint32_t>(ph, 16);
    const uint32_t memsz = read_at<uint32_t>(ph, 20);
    std::memcpy(reinterpret_cast<void *>(base + vaddr), image + read_at<uint32_t>(ph, 4), filesz);
    std::memset(reinterpret_cast<void *>(base + vaddr + filesz), 0, memsz - filesz);
  }
  uint32_t rela = 0, rela_bytes = 0, jmprel = 0, jmprel_bytes = 0, init = 0, init_array = 0, init_bytes = 0;
  uint32_t relr = 0;
  for (uint32_t offset = 0; offset + 8 <= dyn_bytes; offset += 8) {
    const int32_t tag = read_at<int32_t>(image, dyn_offset + offset);
    const uint32_t value = read_at<uint32_t>(image, dyn_offset + offset + 4);
    if (tag == DT_NULL)
      break;
    switch (tag) {
      case DT_HASH:
        pkg.hash_ = reinterpret_cast<const uint32_t *>(base + value);
        break;
      case DT_STRTAB:
        pkg.strtab_ = reinterpret_cast<const char *>(base + value);
        break;
      case DT_SYMTAB:
        pkg.symtab_ = reinterpret_cast<const uint8_t *>(base + value);
        break;
      case DT_RELA:
        rela = value;
        break;
      case DT_RELASZ:
        rela_bytes = value;
        break;
      case DT_JMPREL:
        jmprel = value;
        break;
      case DT_PLTRELSZ:
        jmprel_bytes = value;
        break;
      case DT_INIT:
        init = value;
        break;
      case DT_FINI:
        pkg.fini_ = value != 0 ? base + value : 0;
        break;
      case DT_INIT_ARRAY:
        init_array = value;
        break;
      case DT_INIT_ARRAYSZ:
        init_bytes = value;
        break;
      case DT_FINI_ARRAY:
        pkg.fini_array_ = base + value;
        break;
      case DT_FINI_ARRAYSZ:
        pkg.fini_count_ = value / sizeof(uintptr_t);
        break;
      case DT_RELR:
        relr = value;
        break;
      case DT_TEXTREL:
        this->release_(pkg);
        return this->fail_("package needs relocations in its code");
      default:
        break;
    }
  }
  if (pkg.symtab_ == nullptr || pkg.strtab_ == nullptr) {
    this->release_(pkg);
    return this->fail_("no dynamic symbol table");
  }
  pkg.symbols_ = pkg.hash_ != nullptr ? pkg.hash_[1]
                                      : static_cast<uint32_t>(reinterpret_cast<const uint8_t *>(pkg.strtab_) -
                                                              pkg.symtab_) / sizeof(ElfSym);
  if ((relr != 0 && !this->relocate_relr_(pkg, image, size, relr)) ||
      (rela_bytes != 0 && !this->relocate_(pkg, image + rela, rela_bytes, lookup, ctx)) ||
      (jmprel_bytes != 0 && !this->relocate_(pkg, image + jmprel, jmprel_bytes, lookup, ctx))) {
    const char *error = this->error_;
    this->release_(pkg);
    return this->fail_(error);
  }
  pkg.init_ = init != 0 ? base + init : 0;
  pkg.init_array_ = base + init_array;
  pkg.init_bytes_ = init_bytes;
  ESP_LOGD(TAG, "loaded at 0x%08x, data 0x%08x-0x%08x", static_cast<unsigned>(base),
           static_cast<unsigned>(base + data_start), static_cast<unsigned>(base + data_end));
  return true;
}

void PackageLoader::finish(LoadedPackage &pkg) {
  if (pkg.window_ == nullptr) {
    pkg.next_ = loaded_head;
    loaded_head = &pkg;
    if (pkg.init_ != 0)
      reinterpret_cast<void (*)()>(pkg.init_)();
    for (uint32_t i = 0; i < pkg.init_bytes_ / sizeof(uintptr_t); i++) {
      uintptr_t fn;
      std::memcpy(&fn, reinterpret_cast<const void *>(pkg.init_array_ + i * sizeof(uintptr_t)), sizeof(fn));
      if (fn != 0 && fn != UINTPTR_MAX)
        reinterpret_cast<void (*)()>(fn)();
    }
  }
  pkg.ready_ = true;
}

bool PackageLoader::load_block(uint8_t *block, size_t size, size_t capacity, LoadedPackage &pkg) {
  this->error_ = nullptr;
  if (pkg.ok())
    return true;
  if (size < 52 || std::memcmp(block, "\x7f" "ELF", 4) != 0 || block[4] != 1 || block[5] != 1 ||
      read_at<uint16_t>(block, 18) != EM_RISCV || read_at<uint16_t>(block, 16) != ET_EXEC)
    return this->fail_("not a RISC-V window image");
  pkg.ready_ = this->load_window_(block, size, pkg, block, capacity);
  return pkg.ready_;
}

bool PackageLoader::load_window_(const uint8_t *image, size_t size, LoadedPackage &pkg, uint8_t *own,
                                 size_t capacity) {
  const uint32_t entry = read_at<uint32_t>(image, 24);
  const uint32_t phoff = read_at<uint32_t>(image, 28);
  const uint16_t phentsize = read_at<uint16_t>(image, 42);
  const uint16_t phnum = read_at<uint16_t>(image, 44);
  if (phentsize < 32 || phoff + static_cast<size_t>(phnum) * phentsize > size)
    return this->fail_("program headers outside the image");
  uintptr_t window = UINTPTR_MAX;
  uint32_t code_bytes = 0;
  uintptr_t data_start = UINTPTR_MAX;
  uintptr_t data_end = 0;
  for (uint16_t i = 0; i < phnum; i++) {
    const uint8_t *ph = image + phoff + i * phentsize;
    if (read_at<uint32_t>(ph, 0) != PT_LOAD)
      continue;
    const uint32_t offset = read_at<uint32_t>(ph, 4);
    const uint32_t vaddr = read_at<uint32_t>(ph, 8);
    const uint32_t filesz = read_at<uint32_t>(ph, 16);
    const uint32_t memsz = read_at<uint32_t>(ph, 20);
    if (offset + static_cast<size_t>(filesz) > size)
      return this->fail_("segment outside the image");
    if (read_at<uint32_t>(ph, 24) & PF_X) {
      if (filesz != memsz || vaddr < offset || (window != UINTPTR_MAX && vaddr - offset != window))
        return this->fail_("window code segment is not its file image");
      window = vaddr - offset;
      code_bytes = std::max(code_bytes, offset + filesz);
    } else {
      data_start = std::min<uintptr_t>(data_start, vaddr);
      data_end = std::max<uintptr_t>(data_end, vaddr + memsz);
    }
  }
  if (window == UINTPTR_MAX || window % PAGE != 0 || entry < window || entry >= window + code_bytes)
    return this->fail_("no code window");
  const uint32_t mapped_bytes = (code_bytes + PAGE - 1) & ~(PAGE - 1);
  const bool in_place = own != nullptr && reinterpret_cast<uintptr_t>(own) % PAGE == 0 && capacity >= mapped_bytes;
  void *mapped = nullptr;
  if (in_place) {
    esp_cache_msync(own, mapped_bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    esp_paddr_t paddr = 0;
    mmu_target_t target{};
    esp_err_t err = esp_mmu_vaddr_to_paddr(own, &paddr, &target);
    if (err == ESP_OK) {
      err = esp_mmu_map_virt(window, paddr, mapped_bytes, MMU_TARGET_PSRAM0, static_cast<mmu_mem_caps_t>(CODE_CAPS),
                             ESP_MMU_MMAP_FLAG_PADDR_SHARED, &mapped);
    }
    if (err != ESP_OK) {
      snprintf(this->detail_, sizeof(this->detail_), "mapping window 0x%08x failed: %s",
               static_cast<unsigned>(window), esp_err_to_name(err));
      return this->fail_(this->detail_);
    }
    esp_cache_msync(reinterpret_cast<void *>(window), mapped_bytes,
                    ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST);
  } else {
    if (!this->map_pages_(window, window + mapped_bytes, CODE_CAPS))
      return false;
    if (!this->write_code_(window, image, code_bytes, mapped_bytes)) {
      this->unmap_pages_(window, window + mapped_bytes);
      return this->fail_("package code page missing");
    }
  }
  const auto *descriptor = reinterpret_cast<const package_window_t *>(entry);
  if (descriptor->magic != PACKAGE_WINDOW_MAGIC || descriptor->abi_version != ESPHOME_MODULE_ABI_VERSION) {
    if (in_place)
      esp_mmu_unmap(mapped);
    else
      this->unmap_pages_(window, window + mapped_bytes);
    return this->fail_("window descriptor does not match this core");
  }
  if (data_end > data_start && !this->map_pages_(data_start, data_end, DATA_CAPS)) {
    if (in_place)
      esp_mmu_unmap(mapped);
    else
      this->unmap_pages_(window, window + mapped_bytes);
    return false;
  }
  for (uint16_t i = 0; i < phnum; i++) {
    const uint8_t *ph = image + phoff + i * phentsize;
    if (read_at<uint32_t>(ph, 0) != PT_LOAD || (read_at<uint32_t>(ph, 24) & PF_X))
      continue;
    const uint32_t vaddr = read_at<uint32_t>(ph, 8);
    const uint32_t filesz = read_at<uint32_t>(ph, 16);
    const uint32_t memsz = read_at<uint32_t>(ph, 20);
    std::memcpy(reinterpret_cast<void *>(vaddr), image + read_at<uint32_t>(ph, 4), filesz);
    std::memset(reinterpret_cast<void *>(vaddr + filesz), 0, memsz - filesz);
  }
  pkg.base_ = window;
  pkg.image_ = image;
  pkg.data_start_ = data_end > data_start ? data_start - window : 0;
  pkg.data_end_ = data_end > data_start ? data_end - window : 0;
  pkg.window_ = descriptor;
  pkg.code_mapped_ = mapped;
  pkg.code_bytes_ = mapped_bytes;
  pkg.code_pages_ = in_place ? 0 : mapped_bytes;
  pkg.code_block_ = nullptr;
  pkg.next_ = loaded_head;
  loaded_head = &pkg;
  for (auto *fn = descriptor->init_start; fn != nullptr && fn < descriptor->init_end; fn++) {
    if (*fn != nullptr)
      (*fn)();
  }
  ESP_LOGD(TAG, "window at 0x%08x, data 0x%08x-0x%08x", static_cast<unsigned>(window),
           static_cast<unsigned>(data_start), static_cast<unsigned>(data_end));
  return true;
}

void PackageLoader::unload(LoadedPackage &pkg) {
  this->begin_unload(pkg);
  while (!this->release_step(pkg)) {
  }
}

bool PackageLoader::release_step(LoadedPackage &pkg) {
  if (!pkg.releasing_)
    return true;
  const uintptr_t ends[2] = {pkg.data_end_ > pkg.data_start_ ? pkg.base_ + pkg.data_end_ : 0,
                             pkg.code_pages_ != 0 ? pkg.base_ + pkg.code_pages_ : 0};
  while (pkg.release_part_ < 2) {
    const uintptr_t end = (ends[pkg.release_part_] + PAGE - 1) & ~(PAGE - 1);
    if (pkg.release_next_ >= end) {
      pkg.release_part_++;
      pkg.release_next_ = pkg.release_part_ == 1 ? pkg.base_ & ~(PAGE - 1) : 0;
      continue;
    }
    const uintptr_t vaddr = pkg.release_next_;
    pkg.release_next_ += PAGE;
    if (this->release_page_(vaddr))
      return false;
  }
  if (pkg.code_mapped_ != nullptr)
    esp_mmu_unmap(pkg.code_mapped_);
  if (pkg.code_block_ != nullptr)
    heap_caps_free(pkg.code_block_);
  pkg = LoadedPackage{};
  return true;
}

void PackageLoader::begin_unload(LoadedPackage &pkg) {
  if (!pkg.ok())
    return;
  for (LoadedPackage **link = &loaded_head; *link != nullptr; link = &(*link)->next_) {
    if (*link != &pkg)
      continue;
    *link = pkg.next_;
    while (pkg.exit_count_ > 0) {
      const PackageExit exit = pkg.exits_[--pkg.exit_count_];
      exit.fn(exit.arg);
    }
    for (uint32_t i = pkg.fini_count_; i > 0; i--) {
      uintptr_t fn;
      std::memcpy(&fn, reinterpret_cast<const void *>(pkg.fini_array_ + (i - 1) * sizeof(uintptr_t)), sizeof(fn));
      if (fn != 0 && fn != UINTPTR_MAX)
        reinterpret_cast<void (*)()>(fn)();
    }
    if (pkg.fini_ != 0)
      reinterpret_cast<void (*)()>(pkg.fini_)();
    break;
  }
  if (pkg.exits_ != nullptr)
    RAMAllocator<PackageExit>(RAMAllocator<PackageExit>::ALLOC_EXTERNAL).deallocate(pkg.exits_, pkg.exit_capacity_);
  pkg.exits_ = nullptr;
  pkg.exit_count_ = 0;
  pkg.exit_capacity_ = 0;
  if (pkg.window_ == nullptr)
    drop_data_lines(pkg.base_, pkg.data_start_, pkg.data_end_);
  pkg.ready_ = false;
  pkg.releasing_ = true;
  pkg.release_part_ = 0;
  pkg.release_next_ = (pkg.base_ + pkg.data_start_) & ~(PAGE - 1);
}

void PackageLoader::release_(LoadedPackage &pkg) {
  if (pkg.exits_ != nullptr)
    RAMAllocator<PackageExit>(RAMAllocator<PackageExit>::ALLOC_EXTERNAL).deallocate(pkg.exits_, pkg.exit_capacity_);
  if (pkg.window_ == nullptr)
    drop_data_lines(pkg.base_, pkg.data_start_, pkg.data_end_);
  if (pkg.data_end_ > pkg.data_start_)
    this->unmap_pages_(pkg.base_ + pkg.data_start_, pkg.base_ + pkg.data_end_);
  if (pkg.code_pages_ != 0)
    this->unmap_pages_(pkg.base_, pkg.base_ + pkg.code_pages_);
  if (pkg.code_mapped_ != nullptr)
    esp_mmu_unmap(pkg.code_mapped_);
  if (pkg.code_block_ != nullptr)
    heap_caps_free(pkg.code_block_);
  pkg = LoadedPackage{};
}

int PackageLoader::at_exit(void (*fn)(void *), void *arg, void *dso) {
  LoadedPackage *pkg = loaded_head;
  while (pkg != nullptr && !pkg->owns(dso))
    pkg = pkg->next_;
  if (pkg == nullptr)
    return __cxa_atexit(fn, arg, dso);
  if (pkg->exit_count_ == pkg->exit_capacity_) {
    const uint16_t capacity = pkg->exit_capacity_ == 0 ? 8 : pkg->exit_capacity_ * 2;
    RAMAllocator<PackageExit> allocator(RAMAllocator<PackageExit>::ALLOC_EXTERNAL);
    PackageExit *grown = allocator.allocate(capacity);
    if (grown == nullptr)
      return -1;
    if (pkg->exits_ != nullptr) {
      std::memcpy(grown, pkg->exits_, pkg->exit_count_ * sizeof(PackageExit));
      allocator.deallocate(pkg->exits_, pkg->exit_capacity_);
    }
    pkg->exits_ = grown;
    pkg->exit_capacity_ = capacity;
  }
  pkg->exits_[pkg->exit_count_++] = PackageExit{fn, arg};
  return 0;
}

}

#endif
