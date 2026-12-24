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
    struct MemoryUsage {
        std::size_t used_bytes{};
        std::size_t reserved_bytes{};
        std::size_t buffer_count{};
    };
    [[nodiscard]] MemoryUsage memory_usage() const noexcept {
        return {
            pixels_.size() * sizeof(std::uint32_t) +
                front_buffer_.size() * sizeof(std::uint32_t) +
                depth_buffer_.size() * sizeof(float),
            pixels_.capacity() * sizeof(std::uint32_t) +
                front_buffer_.capacity() * sizeof(std::uint32_t) +
                depth_buffer_.capacity() * sizeof(float),
            3U
        };
    }

    struct Snapshot {
        std::uint32_t width{0}, height{0};
        std::vector<std::uint32_t> pixels, front_buffer;
        std::vector<float> depth_buffer;
        std::uint64_t present_count{0}, generation{0};
        bool alpha_blend_enabled{false};
    };
    [[nodiscard]] Snapshot capture_snapshot() const {
        return Snapshot{width_, height_, pixels_, front_buffer_, depth_buffer_,
                        present_count_, generation_, alpha_blend_enabled_};
    }
    [[nodiscard]] bool capture_snapshot(Snapshot& destination) const noexcept {
        try {
            destination.pixels = pixels_;
            destination.front_buffer = front_buffer_;
            destination.depth_buffer = depth_buffer_;
        } catch (...) {
            return false;
        }
        destination.width = width_;
        destination.height = height_;
        destination.present_count = present_count_;
        destination.generation = generation_;
        destination.alpha_blend_enabled = alpha_blend_enabled_;
        return true;
    }
    [[nodiscard]] static bool valid_snapshot(const Snapshot& snapshot) noexcept {
        if (snapshot.width > 1920U || snapshot.height > 1080U ||
            ((snapshot.width == 0U) != (snapshot.height == 0U)))
            return false;
        const auto expected = static_cast<std::uint64_t>(snapshot.width) *
                              snapshot.height;
        return expected == snapshot.pixels.size() &&
            (snapshot.front_buffer.empty() ||
             snapshot.front_buffer.size() == snapshot.pixels.size()) &&
            (snapshot.depth_buffer.empty() ||
             snapshot.depth_buffer.size() == snapshot.pixels.size());
    }
    [[nodiscard]] bool restore_snapshot(const Snapshot& snapshot) {
        if (!valid_snapshot(snapshot)) return false;
        // Allocate and populate every replacement before touching live state.
        // Vector swaps are noexcept with the standard allocator, so allocation
        // failure leaves all three active buffers and their metadata intact.
        std::vector<std::uint32_t> restored_pixels;
        std::vector<std::uint32_t> restored_front;
        std::vector<float> restored_depth;
        try {
            restored_pixels = snapshot.pixels;
            restored_front = snapshot.front_buffer;
            restored_depth = snapshot.depth_buffer;
            const auto expected = static_cast<std::uint64_t>(snapshot.width) *
                                  snapshot.height;
            if (restored_depth.empty() && expected != 0U)
                restored_depth.assign(static_cast<std::size_t>(expected), 1.0F);
        } catch (...) {
            return false;
        }
        pixels_.swap(restored_pixels);
        front_buffer_.swap(restored_front);
        depth_buffer_.swap(restored_depth);
        width_ = snapshot.width;
        height_ = snapshot.height;
        present_count_ = snapshot.present_count;
        generation_ = snapshot.generation;
        alpha_blend_enabled_ = snapshot.alpha_blend_enabled;
        return true;
    }
    // Copy the current guest-visible frame into reusable staging storage.
    // Allocation failures may change only the staging object, never the live frame.
    [[nodiscard]] bool copy_state_from(const XenosFramebuffer& source) noexcept {
        try {
            pixels_ = source.pixels_;
            front_buffer_ = source.front_buffer_;
            depth_buffer_ = source.depth_buffer_;
        } catch (...) {
            return false;
        }
        width_ = source.width_;
        height_ = source.height_;
        present_count_ = source.present_count_;
        generation_ = source.generation_;
        alpha_blend_enabled_ = source.alpha_blend_enabled_;
        return true;
    }
    // Exchange only guest-visible framebuffer state. Vector swaps are
    // noexcept with the standard allocator and keep publication allocation-free.
    void swap_snapshot_state(XenosFramebuffer& other) noexcept {
        using std::swap;
        swap(width_, other.width_);
        swap(height_, other.height_);
        pixels_.swap(other.pixels_);
        front_buffer_.swap(other.front_buffer_);
        depth_buffer_.swap(other.depth_buffer_);
        swap(present_count_, other.present_count_);
        swap(generation_, other.generation_);
        swap(alpha_blend_enabled_, other.alpha_blend_enabled_);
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
            std::vector<float> replacement_depth(
                static_cast<std::size_t>(count), 1.0F);
            pixels_.swap(replacement);
            depth_buffer_.swap(replacement_depth);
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
    // Rasterize a clipped triangle with a per-pixel depth test. Screen-space
    // z is linearly interpolated, while color is perspective-corrected using
    // reciprocal clip-w supplied by the vertex stage.
    [[nodiscard]] bool draw_triangle_interpolated(
        const std::array<float,3>& a, const std::array<float,3>& b,
        const std::array<float,3>& c,
        const std::array<float,4>& ca, const std::array<float,4>& cb,
        const std::array<float,4>& cc,
        float inv_wa = 1.0F, float inv_wb = 1.0F,
        float inv_wc = 1.0F,
        const std::array<float,4>* ta=nullptr,
        const std::array<float,4>* tb=nullptr,
        const std::array<float,4>* tc=nullptr,
        bool (*fragment)(void*,const std::array<float,4>&,
                         const std::array<float,4>&,float,
                         std::array<float,4>&) noexcept=nullptr,
        void* fragment_context=nullptr,
        bool (*fragment_depth)(void*,const std::array<float,4>&,
            const std::array<float,4>&,float,std::array<float,4>&,
            float&) noexcept=nullptr) noexcept {
        if (pixels_.empty() || depth_buffer_.size() != pixels_.size())
            return false;
        const auto finite_vertex=[](const auto& v) noexcept {
            return std::isfinite(v[0]) && std::isfinite(v[1]) &&
                   std::isfinite(v[2]);
        };
        if (!finite_vertex(a) || !finite_vertex(b) || !finite_vertex(c) ||
            !std::isfinite(inv_wa) || !std::isfinite(inv_wb) ||
            !std::isfinite(inv_wc) || inv_wa <= 0.0F ||
            inv_wb <= 0.0F || inv_wc <= 0.0F)
            return false;
        const auto edge=[](float ax,float ay,float bx,float by,
                           float px,float py) noexcept {
            return (bx-ax)*(py-ay)-(by-ay)*(px-ax);
        };
        const std::array<float,3>* v0=&a;
        const std::array<float,3>* v1=&b;
        const std::array<float,3>* v2=&c;
        const std::array<float,4>* c0=&ca;
        const std::array<float,4>* c1=&cb;
        const std::array<float,4>* c2=&cc;
        const std::array<float,4> zero_uv{};
        const auto* t0=ta?ta:&zero_uv;
        const auto* t1=tb?tb:&zero_uv;
        const auto* t2=tc?tc:&zero_uv;
        float iw0=inv_wa,iw1=inv_wb,iw2=inv_wc;
        float area=edge(a[0],a[1],b[0],b[1],c[0],c[1]);
        if (!std::isfinite(area) || std::fabs(area)<1.0e-8F) return true;
        if (area < 0.0F) {
            std::swap(v1,v2);
            std::swap(c1,c2);
            std::swap(t1,t2);
            std::swap(iw1,iw2);
            area=-area;
        }
        const int min_x=(std::max)(0,static_cast<int>(std::floor(
            (std::min)({(*v0)[0],(*v1)[0],(*v2)[0]}))));
        const int min_y=(std::max)(0,static_cast<int>(std::floor(
            (std::min)({(*v0)[1],(*v1)[1],(*v2)[1]}))));
        const int max_x=(std::min)(static_cast<int>(width_)-1,
            static_cast<int>(std::ceil((std::max)({(*v0)[0],(*v1)[0],(*v2)[0]}))));
        const int max_y=(std::min)(static_cast<int>(height_)-1,
            static_cast<int>(std::ceil((std::max)({(*v0)[1],(*v1)[1],(*v2)[1]}))));
        if(min_x>max_x||min_y>max_y)return true;
        const float inv_area=1.0F/area;
        const float edge0_dx=(*v2)[0]-(*v1)[0];
        const float edge0_dy=(*v2)[1]-(*v1)[1];
        const float edge1_dx=(*v0)[0]-(*v2)[0];
        const float edge1_dy=(*v0)[1]-(*v2)[1];
        const float edge2_dx=(*v1)[0]-(*v0)[0];
        const float edge2_dy=(*v1)[1]-(*v0)[1];
        const auto is_top_left=[](float ax,float ay,float bx,float by) noexcept {
            const float dx=bx-ax,dy=by-ay;
            return dy<0.0F||(dy==0.0F&&dx>0.0F);
        };
        const bool edge0_top_left=is_top_left((*v1)[0],(*v1)[1],(*v2)[0],(*v2)[1]);
        const bool edge1_top_left=is_top_left((*v2)[0],(*v2)[1],(*v0)[0],(*v0)[1]);
        const bool edge2_top_left=is_top_left((*v0)[0],(*v0)[1],(*v1)[0],(*v1)[1]);
        // Callback presence is invariant for this primitive; evaluate it once
        // rather than repeating two pointer comparisons for every pixel.
        const bool has_fragment=fragment!=nullptr||fragment_depth!=nullptr;
        const bool blend_enabled=alpha_blend_enabled_;
        for(int y=min_y;y<=max_y;++y){
            const float py=static_cast<float>(y)+0.5F;
            const float edge0_row_y=py-(*v1)[1];
            const float edge1_row_y=py-(*v2)[1];
            const float edge2_row_y=py-(*v0)[1];
            const std::size_t row_offset=static_cast<std::size_t>(y)*width_;
            auto* const pixel_row=pixels_.data()+row_offset;
            auto* const depth_row=depth_buffer_.data()+row_offset;
            for(int x=min_x;x<=max_x;++x){
            const float px=static_cast<float>(x)+0.5F;
            const float e0=edge0_dx*edge0_row_y-edge0_dy*(px-(*v1)[0]);
            const float e1=edge1_dx*edge1_row_y-edge1_dy*(px-(*v2)[0]);
            const float e2=edge2_dx*edge2_row_y-edge2_dy*(px-(*v0)[0]);
            if((e0<0.0F||(e0==0.0F&&!edge0_top_left))||
               (e1<0.0F||(e1==0.0F&&!edge1_top_left))||
               (e2<0.0F||(e2==0.0F&&!edge2_top_left)))continue;
            const float w0=e0*inv_area;
            const float w1=e1*inv_area;
            const float w2=e2*inv_area;
            const float depth=w0*(*v0)[2]+w1*(*v1)[2]+w2*(*v2)[2];
            if(!std::isfinite(depth)||depth<0.0F||depth>1.0F)continue;
            const auto x_index=static_cast<std::size_t>(x);
            if(!has_fragment&&depth>=depth_row[x_index])continue;
            // Share the perspective-correct barycentric coefficients across
            // every color and texture-coordinate component for this pixel.
            const float perspective0=w0*iw0;
            const float perspective1=w1*iw1;
            const float perspective2=w2*iw2;
            const float reciprocal_w=perspective0+perspective1+perspective2;
            if(!std::isfinite(reciprocal_w)||reciprocal_w<=1.0e-20F)continue;
            if(has_fragment){
                std::array<float,4> interpolated_color{},uv{},shaded{};
                for(std::size_t k=0;k<4U;++k){
                    interpolated_color[k]=(perspective0*(*c0)[k]+
                        perspective1*(*c1)[k]+perspective2*(*c2)[k])/reciprocal_w;
                    uv[k]=(perspective0*(*t0)[k]+perspective1*(*t1)[k]+
                           perspective2*(*t2)[k])/reciprocal_w;
                }
                float output_depth=depth;
                const bool fragment_ok=fragment_depth!=nullptr
                    ? fragment_depth(fragment_context,interpolated_color,uv,
                        depth,shaded,output_depth)
                    : fragment(fragment_context,interpolated_color,uv,depth,shaded);
                if(!fragment_ok)return false;
                if(!std::isfinite(output_depth)||output_depth<0.0F||
                   output_depth>1.0F)return false;
                if(output_depth>=depth_row[x_index])continue;
                for(std::size_t k=0;k<4U;++k){
                    if(!std::isfinite(shaded[k]))return false;
                    shaded[k]=std::clamp(shaded[k],0.0F,1.0F);
                }
                const auto pack=[](float v) noexcept {
                    return static_cast<std::uint32_t>(v*255.0F+0.5F);
                };
                const std::uint32_t src_alpha=pack(shaded[3]);
                const std::uint32_t src_red=pack(shaded[0]);
                const std::uint32_t src_green=pack(shaded[1]);
                const std::uint32_t src_blue=pack(shaded[2]);
                if(blend_enabled&&src_alpha<255U){
                    const std::uint32_t dst=pixel_row[x_index],ia=255U-src_alpha;
                    const auto blend=[&](std::uint32_t s,std::uint32_t d) noexcept {
                        return (s*src_alpha+d*ia+127U)/255U;};
                    pixel_row[x_index]=(src_alpha+(((dst>>24U)&255U)*ia+127U)/255U)<<24U |
                        blend(src_red,(dst>>16U)&255U)<<16U |
                        blend(src_green,(dst>>8U)&255U)<<8U |
                        blend(src_blue,dst&255U);
                }else pixel_row[x_index]=(src_alpha<<24U)|(src_red<<16U)|
                    (src_green<<8U)|src_blue;
                depth_row[x_index]=output_depth;
                continue;
            }
            const auto channel=[&](std::size_t k) noexcept {
                const float value=(perspective0*(*c0)[k]+
                                   perspective1*(*c1)[k]+
                                   perspective2*(*c2)[k])/reciprocal_w;
                if(!std::isfinite(value))return 0U;
                return static_cast<std::uint32_t>(
                    (std::max)(0.0F,(std::min)(1.0F,value))*255.0F+0.5F);
            };
            const std::uint32_t src_alpha=channel(3);
            const std::uint32_t src_red=channel(0);
            const std::uint32_t src_green=channel(1);
            const std::uint32_t src_blue=channel(2);
            if (blend_enabled && src_alpha < 255U) {
                const std::uint32_t dst=pixel_row[x_index];
                const std::uint32_t inverse_alpha=255U-src_alpha;
                const auto blend=[&](std::uint32_t source,
                                     std::uint32_t destination) noexcept {
                    return (source*src_alpha+destination*inverse_alpha+127U)/255U;
                };
                const auto red=blend(src_red,(dst>>16U)&0xFFU);
                const auto green=blend(src_green,(dst>>8U)&0xFFU);
                const auto blue=blend(src_blue,dst&0xFFU);
                const auto alpha=src_alpha+(((dst>>24U)&0xFFU)*inverse_alpha+127U)/255U;
                pixel_row[x_index]=(alpha<<24U)|(red<<16U)|(green<<8U)|blue;
            } else {
                pixel_row[x_index]=(src_alpha<<24U)|(src_red<<16U)|
                                (src_green<<8U)|src_blue;
            }
            depth_row[x_index]=depth;
            }
        }
        return true;
    }
    // Depth-tested point primitive. Optional fragment shading receives the
    // interpolated color, texture coordinate and depth just like triangle pixels.
    [[nodiscard]] bool draw_point_interpolated(
        const std::array<float,3>& p, const std::array<float,4>& color,
        const std::array<float,4>& texcoord={},
        bool (*fragment)(void*,const std::array<float,4>&,
                         const std::array<float,4>&,float,
                         std::array<float,4>&) noexcept=nullptr,
        void* fragment_context=nullptr,
        bool (*fragment_depth)(void*,const std::array<float,4>&,
            const std::array<float,4>&,float,std::array<float,4>&,
            float&) noexcept=nullptr) noexcept {
        if (pixels_.empty() || !std::isfinite(p[0]) || !std::isfinite(p[1]) ||
            !std::isfinite(p[2]) || p[0] < 0.0F || p[1] < 0.0F ||
            p[0] >= static_cast<float>(width_) ||
            p[1] >= static_cast<float>(height_) ||
            p[2] < 0.0F || p[2] > 1.0F) return false;
        const auto x=static_cast<std::uint32_t>(p[0]);
        const auto y=static_cast<std::uint32_t>(p[1]);
        const auto offset=static_cast<std::size_t>(y)*width_+x;
        std::array<float,4> shaded=color;
        float output_depth=p[2];
        if(fragment!=nullptr||fragment_depth!=nullptr){
            // A false shader result means fragment discard; it must not write
            // color or depth. Shader-produced non-finite values are errors.
            const bool fragment_ok=fragment_depth!=nullptr
                ? fragment_depth(fragment_context,color,texcoord,p[2],shaded,
                    output_depth)
                : fragment(fragment_context,color,texcoord,p[2],shaded);
            if(!fragment_ok)return true;
            if(!std::isfinite(output_depth)||output_depth<0.0F||
               output_depth>1.0F)return false;
            if(output_depth>=depth_buffer_[offset])return true;
            for(float& component:shaded){
                if(!std::isfinite(component))return false;
                component=std::clamp(component,0.0F,1.0F);
            }
        }else{
            if(p[2]>=depth_buffer_[offset])return true;
            // Preserve the legacy unshaded point behavior: non-finite vertex
            // channels are sanitized to zero before framebuffer conversion.
            for(float& component:shaded){
                if(!std::isfinite(component))component=0.0F;
                component=std::clamp(component,0.0F,1.0F);
            }
        }
        const auto pack=[](float v) noexcept {
            return static_cast<std::uint32_t>(v*255.0F+0.5F);
        };
        const auto a=pack(shaded[3]),r=pack(shaded[0]),
                   g=pack(shaded[1]),b=pack(shaded[2]);
        if(alpha_blend_enabled_&&a<255U){
            const std::uint32_t dst=pixels_[offset],ia=255U-a;
            const auto blend=[&](std::uint32_t s,std::uint32_t d) noexcept {
                return (s*a+d*ia+127U)/255U;
            };
            pixels_[offset]=(a+(((dst>>24U)&255U)*ia+127U)/255U)<<24U |
                blend(r,(dst>>16U)&255U)<<16U |
                blend(g,(dst>>8U)&255U)<<8U | blend(b,dst&255U);
        }else pixels_[offset]=(a<<24U)|(r<<16U)|(g<<8U)|b;
        depth_buffer_[offset]=output_depth;
        return true;
    }

    // DDA line primitive with perspective-correct color/UV and linear depth.
    [[nodiscard]] bool draw_line_interpolated(
        const std::array<float,3>& a, const std::array<float,3>& b,
        const std::array<float,4>& ca, const std::array<float,4>& cb,
        float inv_wa=1.0F, float inv_wb=1.0F,
        const std::array<float,4>* ta=nullptr,
        const std::array<float,4>* tb=nullptr,
        bool (*fragment)(void*,const std::array<float,4>&,
                         const std::array<float,4>&,float,
                         std::array<float,4>&) noexcept=nullptr,
        void* fragment_context=nullptr,
        bool (*fragment_depth)(void*,const std::array<float,4>&,
            const std::array<float,4>&,float,std::array<float,4>&,
            float&) noexcept=nullptr) noexcept {
        if (pixels_.empty() || !std::isfinite(inv_wa) ||
            !std::isfinite(inv_wb) || inv_wa<=0.0F || inv_wb<=0.0F)
            return false;
        for (float v:a) if(!std::isfinite(v)) return false;
        for (float v:b) if(!std::isfinite(v)) return false;
        const float dx=b[0]-a[0],dy=b[1]-a[1];
        const float steps_f=(std::max)(std::fabs(dx),std::fabs(dy));
        if (!std::isfinite(steps_f) || steps_f>1000000.0F) return false;
        const auto steps=static_cast<std::uint32_t>((std::max)(1.0F,std::ceil(steps_f)));
        const std::array<float,4> zero_uv{};
        const auto& uv_a=ta?*ta:zero_uv;
        const auto& uv_b=tb?*tb:zero_uv;
        for(std::uint32_t i=0;i<=steps;++i){
            const float t=static_cast<float>(i)/static_cast<float>(steps);
            const float x=a[0]+dx*t,y=a[1]+dy*t,z=a[2]+(b[2]-a[2])*t;
            if(x<0.0F||y<0.0F||x>=static_cast<float>(width_)||
               y>=static_cast<float>(height_)||z<0.0F||z>1.0F)continue;
            const float wa=(1.0F-t)*inv_wa,wb=t*inv_wb,den=wa+wb;
            if(!std::isfinite(den)||den<=1.0e-20F)continue;
            std::array<float,4> color{},uv{};
            for(std::size_t k=0;k<4U;++k){
                color[k]=(ca[k]*wa+cb[k]*wb)/den;
                uv[k]=(uv_a[k]*wa+uv_b[k]*wb)/den;
            }
            const std::array<float,3> point{x,y,z};
            if(!draw_point_interpolated(point,color,uv,fragment,
                                        fragment_context,fragment_depth)) return false;
        }
        return true;
    }

    // Standard source-over blending for the software framebuffer path.
    // Native Xenos blend-control register decoding remains a separate task.
    void set_alpha_blending(bool enabled) noexcept {
        alpha_blend_enabled_ = enabled;
    }
    [[nodiscard]] bool alpha_blending_enabled() const noexcept {
        return alpha_blend_enabled_;
    }
    void clear_depth(float depth = 1.0F) noexcept {
        if (!std::isfinite(depth)) return;
        std::fill(depth_buffer_.begin(), depth_buffer_.end(),
                  (std::max)(0.0F, (std::min)(1.0F, depth)));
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
            auto* const destination_row =
                pixels_.data() + static_cast<std::size_t>(dst_y + y) * width_ + dst_x;
            const auto* const source_row =
                source_pixels + static_cast<std::size_t>(sy) * source_width;
            std::uint64_t source_x_numerator = 0;
            for (std::uint32_t x = 0; x < copy_width; ++x) {
                const auto sx = static_cast<std::uint32_t>(
                    source_x_numerator / dst_width);
                destination_row[x] = source_row[sx];
                source_x_numerator += source_width;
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
    std::vector<float> depth_buffer_;
    std::uint64_t present_count_{},generation_{};
    bool alpha_blend_enabled_{false};
};
} // namespace onix360::gpu
