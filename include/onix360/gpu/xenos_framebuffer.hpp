#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <cmath>
#include <vector>
#include <span>

namespace onix360::gpu {

// Host-side software framebuffer scaffold. Its command IDs are Onix360-internal;
// they are not claimed to decode native Xenos PM4 packets.
class XenosFramebuffer {
public:
    struct Snapshot {
        std::uint32_t width{0}, height{0};
        std::vector<std::uint32_t> pixels, front_buffer;
        std::uint64_t present_count{0}, generation{0};
    };
    [[nodiscard]] Snapshot capture_snapshot() const {
        return Snapshot{width_, height_, pixels_, front_buffer_,
                        present_count_, generation_};
    }
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (snapshot.width > 1920U || snapshot.height > 1080U ||
            ((snapshot.width == 0U) != (snapshot.height == 0U)))
            return false;
        const auto expected = static_cast<std::uint64_t>(snapshot.width) *
                              snapshot.height;
        if (expected != snapshot.pixels.size() ||
            (!snapshot.front_buffer.empty() &&
             snapshot.front_buffer.size() != snapshot.pixels.size()))
            return false;
        width_ = snapshot.width;
        height_ = snapshot.height;
        pixels_ = snapshot.pixels;
        front_buffer_ = snapshot.front_buffer;
        present_count_ = snapshot.present_count;
        generation_ = snapshot.generation;
        return true;
    }
    [[nodiscard]] bool resize(std::uint32_t width,std::uint32_t height) {
        if(width==0||height==0||width>1920||height>1080) return false;
        const std::uint64_t count=static_cast<std::uint64_t>(width)*height;
        if(count>std::numeric_limits<std::size_t>::max()/sizeof(std::uint32_t)) return false;
        // Keep the previous framebuffer intact if allocation fails. This is
        // important on low-memory hosts: dimensions must never describe a
        // buffer that was only partially replaced.
        try {
            std::vector<std::uint32_t> replacement(
                static_cast<std::size_t>(count), 0xFF000000U);
            pixels_.swap(replacement);
        } catch (...) {
            return false;
        }
        width_ = width;
        height_ = height;
        front_buffer_.clear();
        ++generation_;
        return true;
    }
    void clear(std::uint32_t rgba) noexcept { std::fill(pixels_.begin(),pixels_.end(),rgba); }
    [[nodiscard]] bool write_pixel(std::uint32_t x,std::uint32_t y,std::uint32_t rgba) noexcept {
        if(x>=width_||y>=height_) return false;
        pixels_[static_cast<std::size_t>(y)*width_+x]=rgba;return true;
    }
    // Minimal host-side triangle rasterization stage for framebuffer tests.
    // It is not a substitute for Xenos PM4 command or shader execution.
    [[nodiscard]] bool draw_triangle(float x0, float y0, float x1, float y1,
                                      float x2, float y2, std::uint32_t rgba) noexcept {
        if (pixels_.empty() || !std::isfinite(x0) || !std::isfinite(y0) ||
            !std::isfinite(x1) || !std::isfinite(y1) ||
            !std::isfinite(x2) || !std::isfinite(y2) ||
            std::fabs(x0) > 1000000.0F || std::fabs(y0) > 1000000.0F ||
            std::fabs(x1) > 1000000.0F || std::fabs(y1) > 1000000.0F ||
            std::fabs(x2) > 1000000.0F || std::fabs(y2) > 1000000.0F) return false;
        float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
        if (area == 0.0F) return false;
        // Normalize winding so the edge tests use one consistent sign.
        if (area < 0.0F) {
            std::swap(x1, x2);
            std::swap(y1, y2);
            area = -area;
        }
        const int min_x = (std::max)(0, static_cast<int>(std::floor((std::min)({x0,x1,x2}))));
        const int min_y = (std::max)(0, static_cast<int>(std::floor((std::min)({y0,y1,y2}))));
        const int max_x = (std::min)(static_cast<int>(width_) - 1,
                                   static_cast<int>(std::ceil((std::max)({x0,x1,x2}))));
        const int max_y = (std::min)(static_cast<int>(height_) - 1,
                                   static_cast<int>(std::ceil((std::max)({y0,y1,y2}))));
        if (min_x > max_x || min_y > max_y) return true;
        const auto edge = [](float ax, float ay, float bx, float by,
                             float px, float py) noexcept {
            return (bx - ax) * (py - ay) - (by - ay) * (px - ax);
        };
        // Top-left fill convention: adjacent triangles own a shared edge once.
        const auto is_top_left = [](float ax, float ay, float bx, float by) noexcept {
            const float dx = bx - ax;
            const float dy = by - ay;
            return dy < 0.0F || (dy == 0.0F && dx > 0.0F);
        };
        const bool edge0_top_left = is_top_left(x1, y1, x2, y2);
        const bool edge1_top_left = is_top_left(x2, y2, x0, y0);
        const bool edge2_top_left = is_top_left(x0, y0, x1, y1);
        for (int y = min_y; y <= max_y; ++y) {
            for (int x = min_x; x <= max_x; ++x) {
                const float px = static_cast<float>(x) + 0.5F;
                const float py = static_cast<float>(y) + 0.5F;
                const float w0 = edge(x1, y1, x2, y2, px, py);
                const float w1 = edge(x2, y2, x0, y0, px, py);
                const float w2 = edge(x0, y0, x1, y1, px, py);
                const bool inside =
                    (w0 > 0.0F || (w0 == 0.0F && edge0_top_left)) &&
                    (w1 > 0.0F || (w1 == 0.0F && edge1_top_left)) &&
                    (w2 > 0.0F || (w2 == 0.0F && edge2_top_left));
                if (inside)
                    pixels_[static_cast<std::size_t>(y) * width_ +
                            static_cast<std::size_t>(x)] = rgba;
            }
        }
        return true;
    }
    [[nodiscard]] bool draw_triangle_interpolated(
        const std::array<float,3>& a, const std::array<float,3>& b,
        const std::array<float,3>& c,
        const std::array<float,4>& ca, const std::array<float,4>& cb,
        const std::array<float,4>& cc) noexcept {
        if (pixels_.empty()) return false;
        const auto finite_vertex=[](const auto& v) noexcept {
            return std::isfinite(v[0]) && std::isfinite(v[1]) &&
                   std::isfinite(v[2]);
        };
        if (!finite_vertex(a) || !finite_vertex(b) || !finite_vertex(c))
            return false;
        const auto edge=[](float ax,float ay,float bx,float by,
                           float px,float py) noexcept {
            return (bx-ax)*(py-ay)-(by-ay)*(px-ax);
        };
        const float area=edge(a[0],a[1],b[0],b[1],c[0],c[1]);
        if (!std::isfinite(area) || std::fabs(area)<1.0e-8F) return true;
        const int min_x=(std::max)(0,static_cast<int>(std::floor(
            (std::min)({a[0],b[0],c[0]}))));
        const int min_y=(std::max)(0,static_cast<int>(std::floor(
            (std::min)({a[1],b[1],c[1]}))));
        const int max_x=(std::min)(static_cast<int>(width_)-1,
            static_cast<int>(std::ceil((std::max)({a[0],b[0],c[0]}))));
        const int max_y=(std::min)(static_cast<int>(height_)-1,
            static_cast<int>(std::ceil((std::max)({a[1],b[1],c[1]}))));
        if(min_x>max_x||min_y>max_y)return true;
        const float inv_area=1.0F/area;
        for(int y=min_y;y<=max_y;++y)for(int x=min_x;x<=max_x;++x){
            const float px=static_cast<float>(x)+0.5F;
            const float py=static_cast<float>(y)+0.5F;
            const float w0=edge(b[0],b[1],c[0],c[1],px,py)*inv_area;
            const float w1=edge(c[0],c[1],a[0],a[1],px,py)*inv_area;
            const float w2=1.0F-w0-w1;
            if(w0<0.0F||w1<0.0F||w2<0.0F)continue;
            const auto channel=[&](std::size_t k) noexcept {
                const float value=w0*ca[k]+w1*cb[k]+w2*cc[k];
                if(!std::isfinite(value))return 0U;
                return static_cast<std::uint32_t>(
                    (std::max)(0.0F,(std::min)(1.0F,value))*255.0F+0.5F);
            };
            pixels_[static_cast<std::size_t>(y)*width_+
                    static_cast<std::size_t>(x)]=
                0xFF000000U|(channel(0)<<16U)|(channel(1)<<8U)|channel(2);
        }
        return true;
    }
    // Bounded linear RGBA8 texture copy with nearest-neighbour scaling.
    // This is a software texture stage, not Xenos tiled/swizzled memory decoding.
    [[nodiscard]] bool blit_rgba8(std::span<const std::uint32_t> source,
        std::uint32_t source_width, std::uint32_t source_height,
        std::uint32_t dst_x, std::uint32_t dst_y,
        std::uint32_t dst_width, std::uint32_t dst_height) noexcept {
        if (source_width == 0 || source_height == 0 || dst_width == 0 ||
            dst_height == 0 || pixels_.empty()) return false;
        const std::uint64_t source_count =
            static_cast<std::uint64_t>(source_width) * source_height;
        if (source_count != source.size() ||
            dst_x >= width_ || dst_y >= height_) return false;
        const auto copy_width = (std::min)(dst_width, width_ - dst_x);
        const auto copy_height = (std::min)(dst_height, height_ - dst_y);

        // A caller may use this framebuffer's own pixels as the source. In
        // that case, destination writes can otherwise overwrite texels that
        // later samples still need. Snapshot only when the source span
        // overlaps the destination storage; keep the common external-source
        // path allocation-free.
        const std::uint32_t* source_pixels = source.data();
        const auto source_begin = reinterpret_cast<std::uintptr_t>(source.data());
        const auto destination_begin = reinterpret_cast<std::uintptr_t>(pixels_.data());
        if (source.size() > std::numeric_limits<std::size_t>::max() /
                                sizeof(std::uint32_t)) return false;
        const auto source_bytes = source.size_bytes();
        const auto destination_bytes = pixels_.size() * sizeof(std::uint32_t);
        const bool source_end_valid =
            source_bytes <= std::numeric_limits<std::uintptr_t>::max() - source_begin;
        const bool destination_end_valid =
            destination_bytes <= std::numeric_limits<std::uintptr_t>::max() -
                                     destination_begin;
        if (!source_end_valid || !destination_end_valid) return false;
        const auto source_end = source_begin + source_bytes;
        const auto destination_end = destination_begin + destination_bytes;
        const bool overlaps = source_begin < destination_end &&
                              destination_begin < source_end;
        std::vector<std::uint32_t> source_snapshot;
        if (overlaps) {
            try {
                source_snapshot.assign(source.begin(), source.end());
            } catch (...) {
                return false;
            }
            source_pixels = source_snapshot.data();
        }

        for (std::uint32_t y = 0; y < copy_height; ++y) {
            const auto sy = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(y) * source_height) / dst_height);
            for (std::uint32_t x = 0; x < copy_width; ++x) {
                const auto sx = static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(x) * source_width) / dst_width);
                pixels_[static_cast<std::size_t>(dst_y + y) * width_ + dst_x + x] =
                    source_pixels[static_cast<std::size_t>(sy) * source_width + sx];
            }
        }
        return true;
    }
    [[nodiscard]] bool present() {
        if (pixels_.empty()) return false;
        // Build the next front buffer separately so an allocation failure
        // cannot destroy the last successfully presented frame.
        try {
            std::vector<std::uint32_t> next_front(pixels_);
            front_buffer_.swap(next_front);
        } catch (...) {
            return false;
        }
        ++present_count_;
        return true;
    }
    [[nodiscard]] const std::vector<std::uint32_t>& pixels() const noexcept{return pixels_;}
    [[nodiscard]] const std::vector<std::uint32_t>& front_buffer() const noexcept{return front_buffer_;}
    [[nodiscard]] std::uint32_t width()const noexcept{return width_;}
    [[nodiscard]] std::uint32_t height()const noexcept{return height_;}
    [[nodiscard]] std::uint64_t present_count()const noexcept{return present_count_;}
    [[nodiscard]] std::uint64_t generation()const noexcept{return generation_;}
private:
    std::uint32_t width_{},height_{};
    std::vector<std::uint32_t> pixels_,front_buffer_;
    std::uint64_t present_count_{},generation_{};
};
} // namespace onix360::gpu
