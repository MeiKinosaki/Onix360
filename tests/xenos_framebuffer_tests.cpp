#include "onix360/gpu/xenos_framebuffer.hpp"
#include <array>
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
static bool fail_second_fragment(void* context,
 const std::array<float,4>& color,const std::array<float,4>&,
 float,std::array<float,4>& output) noexcept {
 auto* calls=static_cast<std::uint32_t*>(context);
 ++*calls;
 output=color;
 return *calls<2U;
}
static bool test_fragment(void*,const std::array<float,4>& color,
 const std::array<float,4>& uv,float depth,
 std::array<float,4>& output) noexcept {
 (void)color;(void)depth;
 output={uv[0],uv[1],0.0F,1.0F};
 return true;
}
static bool test_fragment_depth(void*,const std::array<float,4>&,
 const std::array<float,4>&,float depth,std::array<float,4>& output,
 float& output_depth) noexcept {
 output={0.25F,0.5F,0.75F,1.0F};
 output_depth=depth*0.5F;
 return true;
}
int main(){
 onix360::gpu::XenosFramebuffer fb;int failures=0;
 auto check=[&](bool ok,const char* s){if(!ok){std::cerr<<"FAIL: "<<s<<'\n';++failures;}};
 check(fb.resize(640,480),"allocates bounded software framebuffer");
 // Simulate a fragment failure after an earlier fragment already modified
 // the staging target. The live framebuffer must remain unchanged because
 // the command processor will not publish the failed staging target.
 onix360::gpu::XenosFramebuffer live_frame, failed_stage;
 check(live_frame.resize(8,8)&&failed_stage.copy_state_from(live_frame),
       "prepares live and isolated framebuffers for late fragment failure");
 std::uint32_t fragment_calls=0U;
 const std::array<float,3> fail_a{1.0F,1.0F,0.25F},
                           fail_b{6.0F,1.0F,0.25F},
                           fail_c{1.0F,6.0F,0.25F};
 const std::array<float,4> fail_color{1.0F,0.0F,0.0F,1.0F};
 check(!failed_stage.draw_triangle_interpolated(
           fail_a,fail_b,fail_c,fail_color,fail_color,fail_color,
           1.0F,1.0F,1.0F,nullptr,nullptr,nullptr,
           &fail_second_fragment,&fragment_calls) &&
       fragment_calls==2U,
       "injects a fragment failure after one staged fragment has been written");
 check(failed_stage.pixels()!=live_frame.pixels() &&
       std::all_of(live_frame.pixels().begin(),live_frame.pixels().end(),
                   [](std::uint32_t pixel){return pixel==0xFF000000U;}),
       "late fragment failure changes staging only and preserves the live framebuffer");

 // A completed first primitive followed by a partially shaded second
 // primitive must still remain unpublished as one draw transaction.
 onix360::gpu::XenosFramebuffer multi_live, multi_stage;
 check(multi_live.resize(8,8) && multi_stage.copy_state_from(multi_live),
       "prepares multi-primitive transaction targets");
 const std::array<float,3> first_a{1.0F,1.0F,0.2F},
                           first_b{4.0F,1.0F,0.2F},
                           first_c{1.0F,4.0F,0.2F};
 const std::array<float,3> second_a{4.0F,4.0F,0.2F},
                           second_b{7.0F,4.0F,0.2F},
                           second_c{4.0F,7.0F,0.2F};
 const std::array<float,4> first_color{0.0F,1.0F,0.0F,1.0F};
 const std::array<float,4> second_color{0.0F,0.0F,1.0F,1.0F};
 check(multi_stage.draw_triangle_interpolated(
           first_a,first_b,first_c,first_color,first_color,first_color),
       "completes first triangle in multi-primitive staging target");
 std::uint32_t second_primitive_calls=0U;
 check(!multi_stage.draw_triangle_interpolated(
           second_a,second_b,second_c,second_color,second_color,second_color,
           1.0F,1.0F,1.0F,nullptr,nullptr,nullptr,
           &fail_second_fragment,&second_primitive_calls) &&
       second_primitive_calls==2U,
       "fails second triangle after the first triangle completed in staging");
 check(multi_stage.pixels()!=multi_live.pixels() &&
       multi_stage.pixels()[2U*8U+2U]!=multi_live.pixels()[2U*8U+2U] &&
       std::all_of(multi_live.pixels().begin(),multi_live.pixels().end(),
                   [](std::uint32_t pixel){return pixel==0xFF000000U;}),
       "multi-triangle failure retains staged partial work but leaves live framebuffer untouched");

 // Transactional rendering uses an isolated reusable target and publishes it
 // only by swapping after all primitives complete.
 onix360::gpu::XenosFramebuffer staged;
 check(staged.copy_state_from(fb),"copies live framebuffer into isolated render staging");
 check(staged.write_pixel(7,9,0xFFABCDEFU),"writes only into staged framebuffer");
 check(fb.pixels()[9U*640U+7U]==0xFF000000U,
       "staged framebuffer writes do not mutate the live image");
 fb.swap_snapshot_state(staged);
 check(fb.pixels()[9U*640U+7U]==0xFFABCDEFU,
       "successful staging publication swaps completed pixels into the live image");
 check(staged.pixels()[9U*640U+7U]==0xFF000000U,
       "published staging target retains the previous live image for reuse");

 fb.clear(0xFF112233U);
 check(fb.write_pixel(3,4,0xFFAABBCCU),"writes framebuffer pixel");
 check(!fb.write_pixel(640,4,0),"rejects out-of-range pixel");
 check(fb.present(),"presents frame");
 check(fb.front_buffer().size()==640U*480U &&
       fb.front_buffer()[4U*640U+3U]==0xFFAABBCCU,"front buffer receives rendered frame");
 const auto first_present_count=fb.present_count();
 fb.clear(0xFF000000U);
 check(fb.front_buffer()[4U*640U+3U]==0xFFAABBCCU &&
       fb.present_count()==first_present_count,
       "drawing next frame does not mutate last presented snapshot");
 check(fb.present(),"presents subsequent frame");
 check(fb.front_buffer()[4U*640U+3U]==0xFF000000U &&
       fb.present_count()==first_present_count+1U,
       "successful present atomically publishes next frame");
 check(fb.draw_triangle(10.0F,10.0F,30.0F,10.0F,10.0F,30.0F,0xFFFF0000U),
       "rasterizes a bounded software triangle");
 check(fb.pixels()[15U*640U+15U]==0xFFFF0000U,
       "triangle rasterizer fills an interior pixel");
 check(fb.pixels()[29U*640U+29U]==0xFF000000U,
       "triangle rasterizer leaves pixels outside primitive unchanged");
 check(!fb.draw_triangle(1.0F,1.0F,2.0F,2.0F,3.0F,3.0F,0xFFFFFFFFU),
       "rejects degenerate triangle");
 check(fb.draw_triangle(30.0F,30.0F,10.0F,30.0F,30.0F,10.0F,0xFF00FF00U),
       "rasterizes triangle with reversed winding");
 check(fb.pixels()[20U*640U+20U]==0xFF00FF00U,
       "reversed winding fills an interior pixel");
 // Two triangles form a rectangle. The shared diagonal must be owned by
 // exactly one triangle under the top-left fill convention.
 onix360::gpu::XenosFramebuffer tiled;
 check(tiled.resize(8, 8), "initializes adjacent-triangle coverage target");
 tiled.clear(0xFF000000U);
 check(tiled.draw_triangle(1,1,5,1,5,5,0xFFFF0000U),
       "draws first half of adjacent-triangle rectangle");
 check(tiled.draw_triangle(1,1,5,5,1,5,0xFF00FF00U),
       "draws second half of adjacent-triangle rectangle");
 check(tiled.pixels()[2U*8U+2U] == 0xFFFF0000U,
       "shared diagonal is included by first triangle");
 check(tiled.pixels()[2U*8U+2U] != 0xFF00FF00U,
       "shared diagonal is excluded by adjacent triangle to prevent double ownership");
 check(tiled.pixels()[1U*8U+4U] == 0xFFFF0000U &&
       tiled.pixels()[4U*8U+1U] == 0xFF00FF00U,
       "top and left outer edges follow the top-left fill convention");
 check(fb.draw_triangle(-10.0F,-10.0F,10.0F,-10.0F,10.0F,10.0F,0xFF0000FFU),
       "clips partially off-screen triangle to framebuffer bounds");
 check(fb.pixels()[0]==0xFF0000FFU,
       "clipped triangle writes its visible corner without out-of-bounds access");
 const auto before_offscreen = fb.pixels()[100U*640U+100U];
 check(fb.draw_triangle(-30.0F,-30.0F,-20.0F,-30.0F,-30.0F,-20.0F,0xFFFFFFFFU),
       "accepts fully off-screen non-degenerate triangle as a no-op");
 check(fb.pixels()[100U*640U+100U]==before_offscreen,
       "fully off-screen triangle leaves framebuffer unchanged");
 const std::array<std::uint32_t,4> texture{
  0xFF000001U,0xFF000002U,0xFF000003U,0xFF000004U};
 check(fb.blit_rgba8(texture,2,2,100,100,4,4),
       "scales a bounded linear RGBA8 texture with nearest sampling");
 check(fb.pixels()[100U*640U+100U]==0xFF000001U &&
       fb.pixels()[103U*640U+103U]==0xFF000004U,
       "texture blit maps source texels to destination rectangle");
 check(!fb.blit_rgba8(texture,3,2,100,100,4,4),
       "rejects texture dimensions inconsistent with source storage");
 check(!fb.draw_triangle(0.0F,0.0F,10.0F,0.0F,
                         std::numeric_limits<float>::infinity(),10.0F,0xFFFFFFFFU),
       "rejects non-finite triangle coordinates");
 check(!fb.draw_triangle(0.0F,0.0F,10.0F,0.0F,
                         std::numeric_limits<float>::quiet_NaN(),10.0F,0xFFFFFFFFU),
       "rejects NaN triangle coordinates");
 check(!fb.draw_triangle(0.0F,0.0F,1000001.0F,0.0F,
                         0.0F,10.0F,0xFFFFFFFFU),
       "rejects coordinates outside the rasterizer safety bound");
 check(fb.pixels()[0]==0xFF0000FFU,
       "invalid triangle inputs leave framebuffer pixels unchanged");
 check(!fb.resize(4096,4096),"rejects excessive framebuffer dimensions");
 check(fb.width()==640U && fb.height()==480U && fb.pixels().size()==640U*480U,
       "rejected resize preserves the previous framebuffer state");
 check(fb.front_buffer().size()==640U*480U &&
       fb.front_buffer()[0]==0xFF000000U && fb.present_count()==first_present_count+1U,
       "rejected resize preserves the last presented snapshot and count");
 // Lines and points must execute the same fragment callback as triangles.
 onix360::gpu::XenosFramebuffer fragment_primitives;
 check(fragment_primitives.resize(8,8),"initializes fragment primitive target");
 const std::array<float,4> point_color{1,1,1,1},point_uv{1,0,0,0};
 const std::array<float,3> point_position{3.0F,3.0F,0.25F};
 check(fragment_primitives.draw_point_interpolated(point_position,point_color,
       point_uv,&test_fragment,nullptr),
       "point primitive invokes fragment shading with interpolated UV");
 check(fragment_primitives.pixels()[3U*8U+3U]==0xFFFF0000U,
       "point fragment output is written to framebuffer");
 const std::array<float,3> line_a{1.0F,5.0F,0.2F},line_b{6.0F,5.0F,0.2F};
 const std::array<float,4> uv_a{1,0,0,0},uv_b{0,1,0,0};
 check(fragment_primitives.draw_line_interpolated(line_a,line_b,
       point_color,point_color,1.0F,1.0F,&uv_a,&uv_b,
       &test_fragment,nullptr),
       "line primitive invokes fragment shading with perspective-correct UV");
 check(fragment_primitives.pixels()[5U*8U+3U]==0xFF996600U,
       "line fragment receives perspective-correct UV and shades its sample");
 const std::array<float,3> depth_point{4.0F,4.0F,0.8F};
 check(fragment_primitives.draw_point_interpolated(depth_point,point_color,
       point_uv,nullptr,nullptr,&test_fragment_depth),
       "native fragment depth callback shades point without legacy callback");
 check(fragment_primitives.pixels()[4U*8U+4U]==0xFF4080BFU,
       "native fragment depth callback writes the shaded point color");
 const std::array<float,3> depth_a{1.0F,1.0F,0.8F},
                           depth_b{6.0F,1.0F,0.8F},
                           depth_c{1.0F,6.0F,0.8F};
 check(fragment_primitives.draw_triangle_interpolated(
       depth_a,depth_b,depth_c,point_color,point_color,point_color,
       1.0F,1.0F,1.0F,nullptr,nullptr,nullptr,nullptr,nullptr,
       &test_fragment_depth),
       "native fragment depth callback shades triangle pixels");
 onix360::gpu::XenosFramebuffer perspective_triangle;
 check(perspective_triangle.resize(8,8),
       "initializes perspective color and UV interpolation target");
 const std::array<float,3> perspective_a{1.0F,1.0F,0.25F},
                           perspective_b{6.0F,1.0F,0.25F},
                           perspective_c{1.0F,6.0F,0.25F};
 const std::array<float,4> perspective_uv_a{1.0F,0.0F,0.0F,0.0F},
                           perspective_uv_b{0.0F,1.0F,0.0F,0.0F},
                           perspective_uv_c{0.0F,0.0F,0.0F,0.0F};
 check(perspective_triangle.draw_triangle_interpolated(
       perspective_a,perspective_b,perspective_c,
       point_color,point_color,point_color,1.0F,0.5F,0.25F,
       &perspective_uv_a,&perspective_uv_b,&perspective_uv_c,
       &test_fragment),
       "interpolates perspective-correct triangle color and UV attributes");
 check(perspective_triangle.pixels()[2U*8U+2U]==0xFFA33D00U,
       "shared perspective coefficients preserve expected triangle UV output");
 onix360::gpu::XenosFramebuffer edge_setup_regression;
 check(edge_setup_regression.resize(8,8),
       "initializes incremental triangle-edge regression target");
 const std::array<float,3> edge_a{1.0F,1.0F,0.25F},
                           edge_b{6.0F,1.0F,0.25F},
                           edge_c{1.0F,6.0F,0.25F};
 const std::array<float,4> edge_color{0.25F,0.5F,0.75F,1.0F};
 check(edge_setup_regression.draw_triangle_interpolated(
       edge_a,edge_b,edge_c,edge_color,edge_color,edge_color),
       "rasterizes triangle using row-hoisted edge setup");
 check(edge_setup_regression.pixels()[2U*8U+2U]==0xFF4080BFU,
       "row-hoisted edge setup preserves an interior pixel color");
 onix360::gpu::XenosFramebuffer early_depth_reject;
 check(early_depth_reject.resize(8,8),
       "initializes early depth-rejection regression target");
 const std::array<float,4> near_color{0.0F,1.0F,0.0F,1.0F};
 const std::array<float,4> far_color{1.0F,0.0F,0.0F,1.0F};
 check(early_depth_reject.draw_point_interpolated(
       std::array<float,3>{2.0F,2.0F,0.1F},near_color),
       "writes nearer depth before testing an occluded triangle");
 const auto occlusion_pixel=early_depth_reject.pixels()[2U*8U+2U];
 check(early_depth_reject.draw_triangle_interpolated(
       std::array<float,3>{0.0F,0.0F,0.5F},
       std::array<float,3>{5.0F,0.0F,0.5F},
       std::array<float,3>{0.0F,5.0F,0.5F},
       far_color,far_color,far_color),
       "depth-rejected unshaded triangle completes successfully");
 check(early_depth_reject.pixels()[2U*8U+2U]==occlusion_pixel,
       "early depth rejection preserves the nearer pixel");
 onix360::gpu::XenosFramebuffer interpolated_adjacent;
 check(interpolated_adjacent.resize(8,8),
       "initializes interpolated adjacent-triangle coverage target");
 const std::array<float,3> ia{1.0F,1.0F,0.25F},
                           ib{5.0F,1.0F,0.25F},
                           ic{5.0F,5.0F,0.25F},
                           id{1.0F,5.0F,0.25F};
 const std::array<float,4> red{1.0F,0.0F,0.0F,1.0F},
                           green{0.0F,1.0F,0.0F,1.0F};
 check(interpolated_adjacent.draw_triangle_interpolated(
       ia,ib,ic,red,red,red),
       "draws first interpolated triangle in shared-edge pair");
 check(interpolated_adjacent.draw_triangle_interpolated(
       ia,ic,id,green,green,green),
       "draws second interpolated triangle in shared-edge pair");
 check(interpolated_adjacent.pixels()[2U*8U+2U]==0xFFFF0000U,
       "interpolated shared diagonal is owned by exactly the first triangle");
 check(interpolated_adjacent.pixels()[4U*8U+1U]==0xFF00FF00U,
       "interpolated second triangle retains its non-shared interior coverage");
 onix360::gpu::XenosFramebuffer reversed_interpolated_adjacent;
 check(reversed_interpolated_adjacent.resize(8,8),
       "initializes reversed-winding interpolated coverage target");
 check(reversed_interpolated_adjacent.draw_triangle_interpolated(
       ia,ib,ic,red,red,red),
       "draws reference triangle before reversed-winding neighbor");
 check(reversed_interpolated_adjacent.draw_triangle_interpolated(
       id,ic,ia,green,green,green),
       "draws adjacent interpolated triangle with reversed input winding");
 check(reversed_interpolated_adjacent.pixels()[2U*8U+2U]==0xFFFF0000U,
       "reversed-winding neighbor preserves unique shared-edge ownership");
 check(reversed_interpolated_adjacent.pixels()[4U*8U+1U]==0xFF00FF00U,
       "reversed-winding neighbor still shades its interior");
 const std::array<float,3> farther_point{4.0F,4.0F,0.6F};
 const auto pixel_before_depth_reject=
       fragment_primitives.pixels()[4U*8U+4U];
 check(fragment_primitives.draw_point_interpolated(farther_point,point_color),
       "subsequent farther point is depth rejected");
 check(fragment_primitives.pixels()[4U*8U+4U]==pixel_before_depth_reject,
       "fragment-exported depth remains active for later depth tests");


 // Preserve the pre-shader unshaded-point contract for invalid vertex color.
 onix360::gpu::XenosFramebuffer sanitized_point;
 check(sanitized_point.resize(2,2),"initializes unshaded point compatibility target");
 const std::array<float,4> invalid_point_color{
     std::numeric_limits<float>::quiet_NaN(),0.5F,1.0F,1.0F};
 check(sanitized_point.draw_point_interpolated(
       std::array<float,3>{0.0F,0.0F,0.25F},invalid_point_color),
       "unshaded point sanitizes non-finite vertex color");
 check(sanitized_point.pixels()[0]==0xFF0080FFU,
       "unshaded point maps non-finite color channel to zero");
 // Blitting from the framebuffer's own storage must behave as if the
 // source were immutable for the duration of the operation.
 onix360::gpu::XenosFramebuffer alias;
 check(alias.resize(4,1), "initializes overlapping-blit test target");
 alias.write_pixel(0,0,0xFF000001U);
 alias.write_pixel(1,0,0xFF000002U);
 alias.write_pixel(2,0,0xFF000003U);
 alias.write_pixel(3,0,0xFF000004U);
 const std::span<const std::uint32_t> self_source(alias.pixels());
 check(alias.blit_rgba8(self_source,4,1,1,0,3,1),
       "supports blitting from framebuffer-owned pixel storage");
 check(alias.pixels()[0]==0xFF000001U &&
       alias.pixels()[1]==0xFF000001U &&
       alias.pixels()[2]==0xFF000002U &&
       alias.pixels()[3]==0xFF000003U,
       "overlapping self-blit samples the original source snapshot");
 // Repeated snapshot capture should reuse the destination's allocated storage.
 onix360::gpu::XenosFramebuffer snapshot_source;
 check(snapshot_source.resize(4,4), "initializes reusable framebuffer snapshot source");
 onix360::gpu::XenosFramebuffer::Snapshot reusable_snapshot;
 check(snapshot_source.capture_snapshot(reusable_snapshot),
       "captures framebuffer into caller-owned snapshot");
 const auto* retained_pixels = reusable_snapshot.pixels.data();
 const auto* retained_depth = reusable_snapshot.depth_buffer.data();
 check(snapshot_source.capture_snapshot(reusable_snapshot) &&
       reusable_snapshot.pixels.data() == retained_pixels &&
       reusable_snapshot.depth_buffer.data() == retained_depth,
       "repeated framebuffer capture reuses pixel and depth storage");
 check(onix360::gpu::XenosFramebuffer::valid_snapshot(reusable_snapshot),
       "validates framebuffer snapshot without allocating a framebuffer");


 // Non-integral nearest-neighbour scaling must preserve floor(x * src / dst)
 // in both axes, including a destination clipped by the framebuffer bounds.
 onix360::gpu::XenosFramebuffer scale_up;
 check(scale_up.resize(5,3), "initializes non-integral upscale target");
 const std::array<std::uint32_t,6> upscale_source{
  0xFF000010U,0xFF000020U,0xFF000030U,
  0xFF000040U,0xFF000050U,0xFF000060U};
 check(scale_up.blit_rgba8(upscale_source,3,2,0,0,5,3),
       "upscales non-divisible source dimensions with nearest sampling");
 const std::array<std::uint32_t,15> upscale_expected{
  0xFF000010U,0xFF000010U,0xFF000020U,0xFF000020U,0xFF000030U,
  0xFF000010U,0xFF000010U,0xFF000020U,0xFF000020U,0xFF000030U,
  0xFF000040U,0xFF000040U,0xFF000050U,0xFF000050U,0xFF000060U};
 check(std::equal(scale_up.pixels().begin(),scale_up.pixels().end(),
                  upscale_expected.begin()),
       "upscale uses exact floor-based source coordinates on both axes");

 onix360::gpu::XenosFramebuffer scale_down;
 check(scale_down.resize(3,2), "initializes non-integral downscale target");
 const std::array<std::uint32_t,20> downscale_source{
  0U,1U,2U,3U,4U, 5U,6U,7U,8U,9U,
  10U,11U,12U,13U,14U, 15U,16U,17U,18U,19U};
 check(scale_down.blit_rgba8(downscale_source,5,4,0,0,3,2),
       "downscales non-divisible source dimensions with nearest sampling");
 const std::array<std::uint32_t,6> downscale_expected{0U,1U,3U,10U,11U,13U};
 check(std::equal(scale_down.pixels().begin(),scale_down.pixels().end(),
                  downscale_expected.begin()),
       "downscale preserves floor-based source coordinate selection");

 onix360::gpu::XenosFramebuffer clipped_blit;
 check(clipped_blit.resize(4,4), "initializes clipped blit target");
 const std::array<std::uint32_t,6> clipped_source{
  0xFF000001U,0xFF000002U,0xFF000003U,
  0xFF000004U,0xFF000005U,0xFF000006U};
 check(clipped_blit.blit_rgba8(clipped_source,3,2,2,2,4,3),
       "clips a scaled blit at the right and bottom framebuffer edges");
 check(clipped_blit.pixels()[2U*4U+2U]==0xFF000001U &&
       clipped_blit.pixels()[2U*4U+3U]==0xFF000001U &&
       clipped_blit.pixels()[3U*4U+2U]==0xFF000001U &&
       clipped_blit.pixels()[3U*4U+3U]==0xFF000001U,
       "clipped blit keeps source mapping relative to the full destination rectangle");
 // Snapshot restore must validate before changing any live framebuffer state.
 onix360::gpu::XenosFramebuffer::Snapshot restore_snapshot;
 check(fb.capture_snapshot(restore_snapshot),
       "captures source state for framebuffer restore regression");
 onix360::gpu::XenosFramebuffer restore_target;
 check(restore_target.resize(2,2), "initializes framebuffer restore target");
 restore_target.clear(0xFFABCDEFU);
 check(!restore_target.restore_snapshot(
       [&] { auto invalid=restore_snapshot; invalid.front_buffer.push_back(1U);
             return invalid; }()),
       "rejects malformed framebuffer snapshot");
 check(restore_target.width()==2U && restore_target.height()==2U &&
       restore_target.pixels().size()==4U &&
       restore_target.pixels()[0]==0xFFABCDEFU,
       "invalid framebuffer restore preserves all live buffers and dimensions");
 check(restore_target.restore_snapshot(restore_snapshot),
       "restores a valid framebuffer snapshot");
 check(restore_target.width()==fb.width() &&
       restore_target.height()==fb.height() &&
       restore_target.pixels()==fb.pixels() &&
       restore_target.front_buffer()==fb.front_buffer(),
       "valid restore publishes pixels and front buffer together");
 return failures?EXIT_FAILURE:EXIT_SUCCESS;
}
