#pragma once
#include "prime-bytes.hpp"
#include "tuning.hpp"
#include <cstdlib>
#ifdef __linux__
#include <sys/mman.h>
#endif
#include <algorithm>
#include <array>
#include <memory>
#include <vector>

namespace bands {
inline uint16_t* allocateHugePages([[maybe_unused]] std::size_t count) {
#ifdef __linux__
    constexpr size_t alignment=size_t{2}<<20;
    const size_t length=(count*sizeof(uint16_t)+alignment-1)/alignment*alignment;
    void* p=nullptr;
    if (posix_memalign(&p,alignment,length)==0) {
        if (madvise(p,length,MADV_HUGEPAGE)==0) return static_cast<uint16_t*>(p);
        std::free(p);
    }
#endif
    return nullptr;
}

constexpr auto bitFromRemainder=[] {
  std::array<uint8_t,30> bits{};
  for (size_t i=0;i<30;++i)
    if (cofactors::mask[i]!=255) bits[i]=uint8_t(__builtin_ctz(255^cofactors::mask[i]));
  return bits;
}();
// Each lane shares a bitmap tile and a single clear mask. The 16-bit
// payload is just the byte offset. The overflow path also handles higher
// densities and tiny or atypical input windows without a probabilistic bound.
class Lanes {
  std::unique_ptr<uint16_t[]> normalPages;
  std::unique_ptr<uint16_t, decltype(&std::free)> hugePages{nullptr, &std::free};
  uint16_t* marks = nullptr;
  std::vector<uint32_t> sizes;
  std::vector<std::vector<uint16_t>> extra;
  unsigned shift=0, stride=0;
public:
  void init(size_t n,size_t tile) {
    tile=std::min<size_t>(tile,65536);
    shift=__builtin_ctzll(tile);
    stride=unsigned(tile/16+64);
    size_t count=8*(n/tile);
    sizes.resize(count);
    extra.resize(count);
    if constexpr (tuning::hugePages) hugePages.reset(allocateHugePages(count*stride));
    if (hugePages) marks=hugePages.get();
    else {
      normalPages.reset(new uint16_t[count*stride]);
      marks=normalPages.get();
    }
  }
  void add(size_t byte,unsigned remainder) {
    const size_t lane=((byte>>shift)<<3)|bitFromRemainder[remainder];
    const uint16_t offset=uint16_t(byte&((size_t(1)<<shift)-1));
    const auto n=sizes[lane]++;
    if (n<stride) marks[lane*stride+n]=offset;
    else extra[lane].push_back(offset);
  }
  void apply(uint8_t* dest,size_t n,size_t firstByte) {
    const size_t tile=size_t(1)<<shift;
    for (size_t off=0;off<n;off+=tile) {
      const size_t first=((firstByte+off)>>shift)*8;
      for (unsigned bit=0;bit<8;++bit) {
        const auto lane=first+bit;
        const uint8_t mask=uint8_t(~(1u<<bit));
        const auto count=std::min(sizes[lane],stride);
        auto* data=marks+lane*stride;
        for (unsigned j=0;j<count;++j) dest[off+data[j]] &= mask;
        for (uint16_t pos:extra[lane]) dest[off+pos] &= mask;
        extra[lane].clear();
        sizes[lane]=0;
      }
    }
  }
};
}
