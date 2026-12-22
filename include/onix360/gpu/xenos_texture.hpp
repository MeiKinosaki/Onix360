#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include "onix360/gpu/xenos_half_float.hpp"

namespace onix360::gpu {

// Bounded software texture representation. Guest addresses are read only
// through the physical-memory callback. Native Xenos tiled/swizzled layouts
// and format-register decoding are intentionally not guessed here.
class XenosTexture {
public:
    enum class Format : std::uint8_t { RGBA8, BGRA8, R8, RG8, RGBA16F, DXT1, DXT3, DXT5 };
    enum class Filter : std::uint8_t { Nearest, Linear };
    enum class Address : std::uint8_t { Clamp, Repeat, Mirror };
    using ReadDword = bool (*)(void*, std::uint32_t, std::uint32_t&) noexcept;
    struct Level {
        std::uint32_t address{}, width{}, height{}, pitch{};
    };
    struct Sampler {
        Filter min_filter{Filter::Nearest}, mag_filter{Filter::Nearest};
        Address u{Address::Clamp}, v{Address::Clamp};
        float min_lod{0.0F}, max_lod{16.0F}, lod_bias{0.0F};
    };

    [[nodiscard]] bool configure(Format format, std::span<const Level> levels,
                                 ReadDword reader, void* context) noexcept {
        if (reader == nullptr || levels.empty() || levels.size() > 16U) return false;
        const auto bytes=storage_bytes_per_element(format);
        if(bytes==0U)return false;
        for(const auto& level:levels){
            if(level.width==0U||level.height==0U||level.width>8192U||
               level.height>8192U||level.pitch<minimum_row_pitch(format,level.width)||
               static_cast<std::uint64_t>(level.address)+
                 static_cast<std::uint64_t>(level.pitch)*storage_rows(format,level.height)>0x100000000ULL)
                return false;
        }
        format_=format;
        level_count_=levels.size();
        for(std::size_t i=0;i<level_count_;++i) levels_[i]=levels[i];
        reader_=reader;
        context_=context;
        tiled_morton_=false;
        tiled_xenos_=false;
        configured_=true;
        return true;
    }

    // Configure directly from a guest base address. Mip dimensions use
    // floor-halving; levels remain linear and explicitly pitched.
    [[nodiscard]] bool configure_linear(Format format,std::uint32_t base_address,
        std::uint32_t width,std::uint32_t height,std::uint32_t pitch,
        std::uint32_t mip_count,ReadDword reader,void* context) noexcept {
        if(mip_count==0U||mip_count>16U||width==0U||height==0U)return false;
        std::array<Level,16> levels{};
        std::uint64_t address=base_address;
        std::uint32_t w=width,h=height,p=pitch;
        const auto bpp=storage_bytes_per_element(format);
        if(bpp==0U)return false;
        for(std::uint32_t i=0;i<mip_count;++i){
            if(w==0U||h==0U||w>8192U||h>8192U||
               p<minimum_row_pitch(format,w)||address>UINT32_MAX||
               address+static_cast<std::uint64_t>(p)*storage_rows(format,h)>
                   0x100000000ULL)
                return false;
            levels[i]=Level{static_cast<std::uint32_t>(address),w,h,p};
            address+=static_cast<std::uint64_t>(p)*storage_rows(format,h);
            w=(std::max)(1U,w/2U);h=(std::max)(1U,h/2U);
            p=minimum_row_pitch(format,w);
        }
        return configure(format,std::span<const Level>(levels.data(),mip_count),
                         reader,context);
    }

    // Morton-order 2D address helper for power-of-two texture tiles.
    [[nodiscard]] static bool morton_offset(std::uint32_t x,std::uint32_t y,
        std::uint32_t width,std::uint32_t height,std::uint32_t bytes_per_texel,
        std::uint64_t& byte_offset) noexcept {
        if(width==0U||height==0U||bytes_per_texel==0U||
           (width&(width-1U))!=0U||(height&(height-1U))!=0U||
           x>=width||y>=height||width>8192U||height>8192U)return false;
        std::uint64_t index=0U;
        unsigned out_bit=0U;
        const unsigned xb=static_cast<unsigned>(std::countr_zero(width));
        const unsigned yb=static_cast<unsigned>(std::countr_zero(height));
        const unsigned max_bits=(std::max)(xb,yb);
        for(unsigned bit=0;bit<max_bits;++bit){
            if(bit<xb){index|=static_cast<std::uint64_t>((x>>bit)&1U)<<out_bit;++out_bit;}
            if(bit<yb){index|=static_cast<std::uint64_t>((y>>bit)&1U)<<out_bit;++out_bit;}
        }
        if(index>UINT64_MAX/bytes_per_texel)return false;
        byte_offset=index*bytes_per_texel;
        return true;
    }

    // Xenos 2D macro-tiled addressing (32x32 block macrotiles with
    // bank/pipe interleave). This is not ordinary Morton ordering.
    [[nodiscard]] static bool xenos_tiled_offset_2d(
        std::uint32_t x,std::uint32_t y,std::uint32_t pitch_aligned,
        std::uint32_t bytes_per_texel,std::uint64_t& byte_offset) noexcept {
        if(bytes_per_texel==0U||pitch_aligned==0U||
           (pitch_aligned&31U)!=0U||x>=pitch_aligned||
           pitch_aligned>16384U||y>16384U)return false;
        const auto bpp_log2=static_cast<std::uint32_t>(std::countr_zero(bytes_per_texel));
        if((bytes_per_texel&(bytes_per_texel-1U))!=0U||bpp_log2>4U)return false;
        const std::uint64_t outer_blocks=
            ((static_cast<std::uint64_t>(y>>5U)*(pitch_aligned>>5U))+(x>>5U))<<6U;
        const std::uint64_t inner_blocks=
            (static_cast<std::uint64_t>((y>>1U)&7U)<<3U)|(x&7U);
        const std::uint64_t outer_inner_bytes=(outer_blocks|inner_blocks)<<bpp_log2;
        const std::uint32_t bank=(y>>4U)&1U;
        const std::uint32_t pipe=((x>>3U)&3U)^(((y>>3U)&1U)<<1U);
        const std::uint64_t offset=(static_cast<std::uint64_t>(y&1U)<<4U)|
            (static_cast<std::uint64_t>(pipe)<<6U)|
            (static_cast<std::uint64_t>(bank)<<11U)|
            (outer_inner_bytes&0xFULL)|
            (((outer_inner_bytes>>4U)&1U)<<5U)|
            (((outer_inner_bytes>>5U)&7U)<<8U)|
            ((outer_inner_bytes>>8U)<<12U);
        byte_offset=offset;
        return true;
    }

    // Configure a single-level Xenos tiled block-compressed texture.
    // Coordinates passed to the address function are 4x4 compression blocks,
    // not pixels; storage_pitch_blocks is the hardware-aligned block pitch.
    [[nodiscard]] bool configure_xenos_tiled_compressed(
        Format format, std::uint32_t address, std::uint32_t width,
        std::uint32_t height, std::uint32_t storage_pitch_blocks,
        ReadDword reader, void* context) noexcept {
        const std::uint32_t block_bytes =
            format==Format::DXT1 ? 8U :
            ((format==Format::DXT3||format==Format::DXT5) ? 16U : 0U);
        if(block_bytes==0U||reader==nullptr||width==0U||height==0U||
           width>8192U||height>8192U||storage_pitch_blocks==0U||
           (storage_pitch_blocks&31U)!=0U||
           storage_pitch_blocks>16384U||
           (storage_pitch_blocks < ((width+3U)/4U)))
            return false;
        const std::uint64_t storage_rows_blocks=
            (static_cast<std::uint64_t>((height+3U)/4U)+31U)&
                ~std::uint64_t{31U};
        const std::uint64_t extent=
            static_cast<std::uint64_t>(storage_pitch_blocks)*
            storage_rows_blocks*block_bytes;
        if(storage_rows_blocks>16384U||
           static_cast<std::uint64_t>(address)+extent>0x100000000ULL)
            return false;
        format_=format;
        levels_[0]=Level{address,width,height,
            storage_pitch_blocks*block_bytes};
        level_count_=1U;reader_=reader;context_=context;
        tiled_morton_=false;tiled_xenos_=true;configured_=true;
        return true;
    }

    // Configure a single-level native Xenos 2D tiled texture. The storage
    // pitch and height are rounded to the hardware 32x32-block footprint.
    [[nodiscard]] bool configure_xenos_tiled(Format format,
        std::uint32_t address,std::uint32_t width,std::uint32_t height,
        std::uint32_t storage_pitch,ReadDword reader,void* context) noexcept {
        const auto bpp=bytes_per_pixel(format);
        if(bpp==0U||reader==nullptr||width==0U||height==0U||
           width>8192U||height>8192U)return false;
        const std::uint64_t minimum_pitch=(static_cast<std::uint64_t>(width)+31U)&~std::uint64_t{31U};
        const std::uint64_t pitch=(std::max)(minimum_pitch,
            (static_cast<std::uint64_t>(storage_pitch)+31U)&~std::uint64_t{31U});
        const std::uint64_t rows=(static_cast<std::uint64_t>(height)+31U)&~std::uint64_t{31U};
        if(pitch>16384U||rows>16384U||
           static_cast<std::uint64_t>(address)+pitch*rows*bpp>0x100000000ULL)
            return false;
        format_=format;levels_[0]=Level{address,width,height,
            static_cast<std::uint32_t>(pitch*bpp)};
        level_count_=1U;reader_=reader;context_=context;
        tiled_morton_=false;tiled_xenos_=true;configured_=true;
        return true;
    }

    // Configure one power-of-two Morton tiled level. This covers the
    // common 2D Morton layout only; Xenos macro/micro tiling is not implied.
    [[nodiscard]] bool configure_morton(Format format,std::uint32_t address,
        std::uint32_t width,std::uint32_t height,ReadDword reader,
        void* context) noexcept {
        const auto bpp=bytes_per_pixel(format);
        if(bpp==0U||width==0U||height==0U||width>8192U||height>8192U||
           (width&(width-1U))!=0U||(height&(height-1U))!=0U||reader==nullptr)
            return false;
        const std::uint64_t bytes=static_cast<std::uint64_t>(width)*height*bpp;
        if(static_cast<std::uint64_t>(address)+bytes>0x100000000ULL)return false;
        format_=format;levels_[0]=Level{address,width,height,width*bpp};
        level_count_=1U;reader_=reader;context_=context;
        tiled_morton_=true;tiled_xenos_=false;configured_=true;return true;
    }

    [[nodiscard]] bool sample(float u,float v,float lod,const Sampler& sampler,
                              std::array<float,4>& output) const noexcept {
        if(!configured_||!std::isfinite(u)||!std::isfinite(v)||!std::isfinite(lod)||
           !std::isfinite(sampler.min_lod)||!std::isfinite(sampler.max_lod)||
           !std::isfinite(sampler.lod_bias)||sampler.min_lod>sampler.max_lod)
            return false;
        const float selected=std::clamp(lod+sampler.lod_bias,
            sampler.min_lod,sampler.max_lod);
        const auto max_level=static_cast<float>(level_count_-1U);
        const float clamped=std::clamp(selected,0.0F,max_level);
        const auto lo=static_cast<std::size_t>(std::floor(clamped));
        const auto hi=(std::min)(lo+1U,level_count_-1U);
        std::array<float,4> a{},b{};
        const auto filter=selected<=0.0F?sampler.mag_filter:sampler.min_filter;
        if(!sample_level(levels_[lo],u,v,sampler,filter,a))return false;
        if(hi==lo){output=a;return true;}
        if(!sample_level(levels_[hi],u,v,sampler,filter,b))return false;
        const float t=clamped-static_cast<float>(lo);
        for(std::size_t i=0;i<4U;++i)output[i]=a[i]+(b[i]-a[i])*t;
        return true;
    }

    // Bytes addressed in guest memory by this texture's configured levels.
    // This is a guest-resource footprint, not host-owned allocation: XenosTexture
    // stores only fixed-size descriptors and reads texels through the guest reader.
    [[nodiscard]] std::uint64_t guest_storage_bytes() const noexcept {
        if (!configured_) return 0U;
        std::uint64_t total = 0U;
        for (std::size_t i = 0; i < level_count_; ++i) {
            const auto& level = levels_[i];
            std::uint64_t rows = storage_rows(format_, level.height);
            if (tiled_xenos_) {
                rows = (rows + 31U) & ~std::uint64_t{31U};
            }
            const auto pitch = static_cast<std::uint64_t>(level.pitch);
            if (rows != 0U && pitch > UINT64_MAX / rows) return UINT64_MAX;
            const auto bytes = pitch * rows;
            if (bytes > UINT64_MAX - total) return UINT64_MAX;
            total += bytes;
        }
        return total;
    }

    [[nodiscard]] bool configured() const noexcept { return configured_; }
    [[nodiscard]] std::size_t mip_count() const noexcept { return level_count_; }
    [[nodiscard]] static constexpr std::uint32_t bytes_per_pixel(Format f) noexcept {
        switch(f){case Format::RGBA8:case Format::BGRA8:return 4U;
        case Format::R8:return 1U;case Format::RG8:return 2U;
        case Format::RGBA16F:return 8U;case Format::DXT1:case Format::DXT3:case Format::DXT5:return 0U;} return 0U;
    }
private:
    [[nodiscard]] static constexpr std::uint32_t storage_bytes_per_element(Format f) noexcept {
        return f==Format::DXT1?8U:((f==Format::DXT3||f==Format::DXT5)?16U:bytes_per_pixel(f));
    }
    [[nodiscard]] static constexpr std::uint32_t minimum_row_pitch(Format f,std::uint32_t width) noexcept {
        return f==Format::DXT1?((width+3U)/4U)*8U:
            ((f==Format::DXT3||f==Format::DXT5)?((width+3U)/4U)*16U:
             width*bytes_per_pixel(f));
    }
    [[nodiscard]] static constexpr std::uint32_t storage_rows(Format f,std::uint32_t height) noexcept {
        return (f==Format::DXT1||f==Format::DXT3||f==Format::DXT5)?
            (height+3U)/4U:height;
    }
    [[nodiscard]] static float half_to_float(std::uint16_t h) noexcept {
        return detail::half_to_float(h);
    }
    struct GuestReadCache {
        static constexpr std::size_t capacity=16U;
        struct DecodedBlock {
            std::uint64_t address{};
            Format format{};
            bool valid{};
            std::array<std::array<float,4>,4> color_palette{};
            std::array<float,8> alpha_palette{};
        };
        std::array<std::uint32_t,capacity> addresses{};
        std::array<std::uint32_t,capacity> words{};
        std::array<DecodedBlock,4> decoded_blocks{};
        std::size_t count{};
        [[nodiscard]] bool find(std::uint32_t address,std::uint32_t& word) const noexcept {
            for(std::size_t i=0;i<count;++i){
                if(addresses[i]==address){word=words[i];return true;}
            }
            return false;
        }
        void store(std::uint32_t address,std::uint32_t word) noexcept {
            if(count<capacity){addresses[count]=address;words[count]=word;++count;}
        }
        [[nodiscard]] DecodedBlock* find_decoded(std::uint64_t address,Format format) noexcept {
            for(auto& entry:decoded_blocks)
                if(entry.valid&&entry.address==address&&entry.format==format)return &entry;
            return nullptr;
        }
        [[nodiscard]] DecodedBlock* reserve_decoded(std::uint64_t address,Format format) noexcept {
            for(auto& entry:decoded_blocks)if(!entry.valid){
                entry.address=address;entry.format=format;entry.valid=true;return &entry;
            }
            auto& entry=decoded_blocks[static_cast<std::size_t>(
                (address>>3U)%decoded_blocks.size())];
            entry.address=address;entry.format=format;entry.valid=true;return &entry;
        }
    };

    // Read a contiguous byte range while fetching each aligned guest DWORD
    // only once. Texture callbacks can cross subsystem boundaries, so avoid
    // repeating the same memory lookup for every channel or block byte.
    [[nodiscard]] bool read_guest_bytes(std::uint64_t address,
        std::span<std::uint8_t> output,GuestReadCache* cache=nullptr) const noexcept {
        std::size_t copied=0U;
        while(copied<output.size()){
            if(copied>UINT64_MAX-address)return false;
            const auto current=address+copied;
            if(current>UINT32_MAX)return false;
            const auto byte_in_word=static_cast<unsigned>(current&3U);
            const auto aligned=static_cast<std::uint32_t>(current)&~3U;
            std::uint32_t word{};
            if(cache==nullptr||!cache->find(aligned,word)){
                if(!reader_(context_,aligned,word))return false;
                if(cache!=nullptr)cache->store(aligned,word);
            }
            const auto chunk=(std::min)(output.size()-copied,
                static_cast<std::size_t>(4U-byte_in_word));
            for(std::size_t i=0;i<chunk;++i){
                const auto shift=24U-(byte_in_word+static_cast<unsigned>(i))*8U;
                output[copied+i]=static_cast<std::uint8_t>(word>>shift);
            }
            copied+=chunk;
        }
        return true;
    }

    [[nodiscard]] bool read_pixel(const Level& l,std::uint32_t x,std::uint32_t y,
        std::array<float,4>& out,GuestReadCache* cache=nullptr) const noexcept {
        if(format_==Format::DXT1) return read_dxt1_pixel(l,x,y,out,cache);
        if(format_==Format::DXT3||format_==Format::DXT5)
            return read_dxt35_pixel(l,x,y,out,cache);
        const auto bpp=bytes_per_pixel(format_);
        std::uint64_t addr{};
        if(tiled_xenos_){
            std::uint64_t offset{};
            const auto pitch_texels=l.pitch/bpp;
            if(!xenos_tiled_offset_2d(x,y,pitch_texels,bpp,offset))return false;
            addr=static_cast<std::uint64_t>(l.address)+offset;
        } else if(tiled_morton_){
            std::uint64_t offset{};
            if(!morton_offset(x,y,l.width,l.height,bpp,offset))return false;
            addr=static_cast<std::uint64_t>(l.address)+offset;
        } else {
            addr=static_cast<std::uint64_t>(l.address)+
                static_cast<std::uint64_t>(y)*l.pitch+static_cast<std::uint64_t>(x)*bpp;
        }
        // Aligned 32-bit texels already match the guest DWORD callback.
        // Decode the word directly and avoid the temporary byte buffer and
        // per-channel byte extraction used by the general unaligned path.
        if((format_==Format::RGBA8||format_==Format::BGRA8)&&
           (addr&3U)==0U){
            const auto aligned=static_cast<std::uint32_t>(addr);
            std::uint32_t word{};
            if(cache==nullptr||!cache->find(aligned,word)){
                if(!reader_(context_,aligned,word))return false;
                if(cache!=nullptr)cache->store(aligned,word);
            }
            const float c0=static_cast<float>((word>>24U)&0xFFU)/255.0F;
            const float c1=static_cast<float>((word>>16U)&0xFFU)/255.0F;
            const float c2=static_cast<float>((word>>8U)&0xFFU)/255.0F;
            const float c3=static_cast<float>(word&0xFFU)/255.0F;
            out=format_==Format::RGBA8?
                std::array<float,4>{c0,c1,c2,c3}:
                std::array<float,4>{c2,c1,c0,c3};
            return true;
        }
        std::array<std::uint8_t,8> raw{};
        if(!read_guest_bytes(addr,std::span<std::uint8_t>(raw.data(),bpp),cache))
            return false;
        out={0.0F,0.0F,0.0F,1.0F};
        switch(format_){
        case Format::RGBA8: for(int i=0;i<4;++i)out[i]=raw[i]/255.0F;break;
        case Format::BGRA8: out={raw[2]/255.0F,raw[1]/255.0F,raw[0]/255.0F,raw[3]/255.0F};break;
        case Format::R8:out[0]=raw[0]/255.0F;break;
        case Format::RG8:out[0]=raw[0]/255.0F;out[1]=raw[1]/255.0F;break;
        case Format::RGBA16F:
            for(int i=0;i<4;++i)out[i]=half_to_float(
                static_cast<std::uint16_t>((raw[i*2]<<8U)|raw[i*2+1]));
            break;
        case Format::DXT1:case Format::DXT3:case Format::DXT5: return false;
        }
        for(float& c:out)if(!std::isfinite(c))c=0.0F;
        return true;
    }
    [[nodiscard]] bool read_dxt1_pixel(const Level& level,std::uint32_t x,
        std::uint32_t y,std::array<float,4>& out,GuestReadCache* cache) const noexcept {
        std::uint64_t block_address{};
        if(tiled_xenos_){
            std::uint64_t offset{};
            if(!xenos_tiled_offset_2d(x/4U,y/4U,level.pitch/8U,8U,offset))
                return false;
            block_address=static_cast<std::uint64_t>(level.address)+offset;
        }else{
            block_address=static_cast<std::uint64_t>(level.address)+
                static_cast<std::uint64_t>(y/4U)*level.pitch+
                static_cast<std::uint64_t>(x/4U)*8U;
        }
        std::array<std::uint8_t,8> block{};
        if(!read_guest_bytes(block_address,block,cache))return false;
        auto* decoded=cache?cache->find_decoded(block_address,format_):nullptr;
        if(decoded==nullptr){
            decoded=cache?cache->reserve_decoded(block_address,format_):nullptr;
            std::array<std::array<float,4>,4> palette{};
            const auto c0=static_cast<std::uint16_t>(block[0]|
                (static_cast<std::uint16_t>(block[1])<<8U));
            const auto c1=static_cast<std::uint16_t>(block[2]|
                (static_cast<std::uint16_t>(block[3])<<8U));
            const auto expand5=[](std::uint16_t v){return static_cast<float>((v<<3U)|(v>>2U))/255.0F;};
            const auto expand6=[](std::uint16_t v){return static_cast<float>((v<<2U)|(v>>4U))/255.0F;};
            const auto color=[&](std::uint16_t value){
                return std::array<float,4>{expand5((value>>11U)&31U),
                    expand6((value>>5U)&63U),expand5(value&31U),1.0F};
            };
            palette[0]=color(c0);palette[1]=color(c1);
            if(c0>c1){
                for(std::size_t k=0;k<3U;++k){
                    palette[2][k]=(2.0F*palette[0][k]+palette[1][k])/3.0F;
                    palette[3][k]=(palette[0][k]+2.0F*palette[1][k])/3.0F;
                }
                palette[2][3]=palette[3][3]=1.0F;
            }else{
                for(std::size_t k=0;k<3U;++k)
                    palette[2][k]=(palette[0][k]+palette[1][k])*0.5F;
                palette[2][3]=1.0F;palette[3]={0.0F,0.0F,0.0F,0.0F};
            }
            if(decoded)decoded->color_palette=palette;
            else {const auto pixel=(y&3U)*4U+(x&3U);
                const auto selectors=static_cast<std::uint32_t>(block[4])|
                    (static_cast<std::uint32_t>(block[5])<<8U)|
                    (static_cast<std::uint32_t>(block[6])<<16U)|
                    (static_cast<std::uint32_t>(block[7])<<24U);
                out=palette[(selectors>>(pixel*2U))&3U];return true;}
        }
        const auto pixel=(y&3U)*4U+(x&3U);
        const auto selectors=static_cast<std::uint32_t>(block[4])|
            (static_cast<std::uint32_t>(block[5])<<8U)|
            (static_cast<std::uint32_t>(block[6])<<16U)|
            (static_cast<std::uint32_t>(block[7])<<24U);
        out=decoded->color_palette[(selectors>>(pixel*2U))&3U];
        return true;
    }
    [[nodiscard]] bool read_dxt35_pixel(const Level& level,std::uint32_t x,
        std::uint32_t y,std::array<float,4>& out,GuestReadCache* cache) const noexcept {
        std::uint64_t block_address{};
        if(tiled_xenos_){
            std::uint64_t offset{};
            if(!xenos_tiled_offset_2d(x/4U,y/4U,level.pitch/16U,16U,offset))
                return false;
            block_address=static_cast<std::uint64_t>(level.address)+offset;
        }else{
            block_address=static_cast<std::uint64_t>(level.address)+
                static_cast<std::uint64_t>(y/4U)*level.pitch+
                static_cast<std::uint64_t>(x/4U)*16U;
        }
        std::array<std::uint8_t,16> block{};
        if(!read_guest_bytes(block_address,block,cache))return false;

        auto* decoded=cache?cache->find_decoded(block_address,format_):nullptr;
        if(decoded==nullptr){
            decoded=cache?cache->reserve_decoded(block_address,format_):nullptr;
            const auto c0=static_cast<std::uint16_t>(block[8]|
                (static_cast<std::uint16_t>(block[9])<<8U));
            const auto c1=static_cast<std::uint16_t>(block[10]|
                (static_cast<std::uint16_t>(block[11])<<8U));
            const auto color=[](std::uint16_t value){
                return std::array<float,4>{
                    static_cast<float>((((value>>11U)&31U)<<3U)|(((value>>11U)&31U)>>2U))/255.0F,
                    static_cast<float>((((value>>5U)&63U)<<2U)|(((value>>5U)&63U)>>4U))/255.0F,
                    static_cast<float>(((value&31U)<<3U)|((value&31U)>>2U))/255.0F,1.0F};
            };
            std::array<std::array<float,4>,4> palette{};
            palette[0]=color(c0);palette[1]=color(c1);
            for(std::size_t k=0;k<3U;++k){
                palette[2][k]=(2.0F*palette[0][k]+palette[1][k])/3.0F;
                palette[3][k]=(palette[0][k]+2.0F*palette[1][k])/3.0F;
            }
            palette[2][3]=palette[3][3]=1.0F;
            if(decoded)decoded->color_palette=palette;
            if(decoded&&format_==Format::DXT5){
                const std::uint8_t a0=block[0],a1=block[1];
                auto& alpha=decoded->alpha_palette;
                alpha[0]=static_cast<float>(a0)/255.0F;
                alpha[1]=static_cast<float>(a1)/255.0F;
                if(a0>a1){
                    for(std::uint32_t i=1;i<=6U;++i)
                        alpha[i+1U]=static_cast<float>((7U-i)*a0+i*a1)/(7.0F*255.0F);
                }else{
                    for(std::uint32_t i=1;i<=4U;++i)
                        alpha[i+1U]=static_cast<float>((5U-i)*a0+i*a1)/(5.0F*255.0F);
                    alpha[6]=0.0F;alpha[7]=1.0F;
                }
            }
            if(!decoded){
                const auto pixel=(y&3U)*4U+(x&3U);
                const std::uint32_t selectors=static_cast<std::uint32_t>(block[12])|
                    (static_cast<std::uint32_t>(block[13])<<8U)|
                    (static_cast<std::uint32_t>(block[14])<<16U)|
                    (static_cast<std::uint32_t>(block[15])<<24U);
                out=palette[(selectors>>(pixel*2U))&3U];
            }
        }
        const std::uint32_t pixel=(y&3U)*4U+(x&3U);
        const std::uint32_t selectors=static_cast<std::uint32_t>(block[12])|
            (static_cast<std::uint32_t>(block[13])<<8U)|
            (static_cast<std::uint32_t>(block[14])<<16U)|
            (static_cast<std::uint32_t>(block[15])<<24U);
        if(decoded)out=decoded->color_palette[(selectors>>(pixel*2U))&3U];

        if(format_==Format::DXT3){
            const std::uint64_t alpha_bits=
                static_cast<std::uint64_t>(block[0])|
                (static_cast<std::uint64_t>(block[1])<<8U)|
                (static_cast<std::uint64_t>(block[2])<<16U)|
                (static_cast<std::uint64_t>(block[3])<<24U)|
                (static_cast<std::uint64_t>(block[4])<<32U)|
                (static_cast<std::uint64_t>(block[5])<<40U)|
                (static_cast<std::uint64_t>(block[6])<<48U)|
                (static_cast<std::uint64_t>(block[7])<<56U);
            const auto nibble=static_cast<std::uint32_t>((alpha_bits>>(pixel*4U))&0xFU);
            out[3]=static_cast<float>(nibble*17U)/255.0F;
            return true;
        }

        std::array<float,8> alpha{};
        if(decoded)alpha=decoded->alpha_palette;
        else{
            const std::uint8_t a0=block[0],a1=block[1];
            alpha[0]=static_cast<float>(a0)/255.0F;
            alpha[1]=static_cast<float>(a1)/255.0F;
            if(a0>a1){
                for(std::uint32_t i=1;i<=6U;++i)
                    alpha[i+1U]=static_cast<float>((7U-i)*a0+i*a1)/(7.0F*255.0F);
            }else{
                for(std::uint32_t i=1;i<=4U;++i)
                    alpha[i+1U]=static_cast<float>((5U-i)*a0+i*a1)/(5.0F*255.0F);
                alpha[6]=0.0F;alpha[7]=1.0F;
            }
        }
        std::uint64_t alpha_indices=0U;
        for(std::uint32_t i=0;i<6U;++i)
            alpha_indices|=static_cast<std::uint64_t>(block[2U+i])<<(i*8U);
        out[3]=alpha[(alpha_indices>>(pixel*3U))&7U];
        return true;
    }

    [[nodiscard]] static float address_coord(float x,Address mode) noexcept {
        switch(mode){
        case Address::Clamp:return std::clamp(x,0.0F,1.0F);
        case Address::Repeat:return x-std::floor(x);
        case Address::Mirror:{float t=x-2.0F*std::floor(x/2.0F);return t<=1.0F?t:2.0F-t;}
        }return 0.0F;
    }
    [[nodiscard]] bool sample_level(const Level& l,float u,float v,const Sampler& s,
        Filter filter,std::array<float,4>& out) const noexcept {
        u=address_coord(u,s.u);v=address_coord(v,s.v);
        GuestReadCache read_cache;
        const float fx=u*static_cast<float>(l.width)-0.5F;
        const float fy=v*static_cast<float>(l.height)-0.5F;
        if(filter==Filter::Nearest){
            const auto x=static_cast<std::uint32_t>(std::clamp(std::floor(fx+0.5F),0.0F,static_cast<float>(l.width-1U)));
            const auto y=static_cast<std::uint32_t>(std::clamp(std::floor(fy+0.5F),0.0F,static_cast<float>(l.height-1U)));
            return read_pixel(l,x,y,out,&read_cache);
        }
        const float cx=std::clamp(fx,0.0F,static_cast<float>(l.width-1U));
        const float cy=std::clamp(fy,0.0F,static_cast<float>(l.height-1U));
        const auto x0=static_cast<std::uint32_t>(std::floor(cx));
        const auto y0=static_cast<std::uint32_t>(std::floor(cy));
        const auto x1=(std::min)(x0+1U,l.width-1U),y1=(std::min)(y0+1U,l.height-1U);
        std::array<float,4> c00{},c10{},c01{},c11{};
        const float tx=cx-static_cast<float>(x0),ty=cy-static_cast<float>(y0);
        if(!read_pixel(l,x0,y0,c00,&read_cache))return false;
        if(tx==0.0F)c10=c00;
        else if(!read_pixel(l,x1,y0,c10,&read_cache))return false;
        if(ty==0.0F)c01=c00;
        else if(!read_pixel(l,x0,y1,c01,&read_cache))return false;
        if(tx==0.0F)c11=c01;
        else if(ty==0.0F)c11=c10;
        else if(!read_pixel(l,x1,y1,c11,&read_cache))return false;
        for(std::size_t i=0;i<4U;++i){
            const float top=c00[i]+(c10[i]-c00[i])*tx;
            const float bottom=c01[i]+(c11[i]-c01[i])*tx;
            out[i]=top+(bottom-top)*ty;
        }
        return true;
    }
    Format format_{Format::RGBA8};
    std::array<Level,16> levels_{};
    std::size_t level_count_{0};
    ReadDword reader_{nullptr};
    void* context_{nullptr};
    bool configured_{false};
    bool tiled_morton_{false};
    bool tiled_xenos_{false};
};
} // namespace onix360::gpu
