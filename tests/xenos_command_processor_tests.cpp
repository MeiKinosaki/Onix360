#include "onix360/gpu/xenos_command_processor.hpp"
#include <memory>
#include <cstdlib>
#include <limits>
#include <iostream>
#include <array>
#include <bit>
#include <vector>
#include <string>

static_assert(onix360::gpu::saturating_byte_count(0U, sizeof(std::uint32_t)) == 0U);
static_assert(onix360::gpu::saturating_byte_count(7U, sizeof(std::uint32_t)) == 28U);
static_assert(onix360::gpu::saturating_byte_count(
    (std::numeric_limits<std::size_t>::max)(), 2U) ==
    (std::numeric_limits<std::size_t>::max)());
static_assert(onix360::gpu::saturating_byte_count(
    (std::numeric_limits<std::size_t>::max)(), 0U) == 0U);
static_assert([] {
    std::uint32_t output = 0U;
    return onix360::gpu::apply_xenos_endian(0x11223344U, 0U, output) &&
           output == 0x11223344U;
}());
static_assert([] {
    std::uint32_t output = 0U;
    return onix360::gpu::apply_xenos_endian(0x11223344U, 1U, output) &&
           output == 0x22114433U;
}());
static_assert([] {
    std::uint32_t output = 0U;
    return onix360::gpu::apply_xenos_endian(0x11223344U, 2U, output) &&
           output == 0x44332211U;
}());
static_assert([] {
    std::uint32_t output = 0U;
    return onix360::gpu::apply_xenos_endian(0x11223344U, 3U, output) &&
           output == 0x33441122U;
}());
static_assert([] {
    std::uint32_t output = 0U;
    return !onix360::gpu::apply_xenos_endian(0x11223344U, 4U, output);
}());


static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float32x1) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float32x2) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float32x3) == 12U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float32x4) == 16U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float16x2) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::Float16x4) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UNorm8x4) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SNorm8x4) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SNorm16x2) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UNorm16x2) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SNorm16x4) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UNorm16x4) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UInt32x1) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UInt32x2) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UInt32x4) == 16U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SInt32x1) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SInt32x2) == 8U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SInt32x4) == 16U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::UNorm10_10_10_2) == 4U);
static_assert(onix360::gpu::vertex_element_byte_size(onix360::gpu::VertexElementFormat::SNorm10_10_10_2) == 4U);

static_assert(onix360::gpu::XenosCommandProcessor::cp_int_rb_bit == 0x80000000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_ib1_bit == 0x40000000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_ib2_bit == 0x20000000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_ib_error_bit == 0x08000000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_protected_mode_error_bit == 0x02000000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_opcode_error_bit == 0x00800000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_t0_packet_in_ib_bit == 0x00400000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_software_bit == 0x00001000U);
static_assert(onix360::gpu::XenosCommandProcessor::cp_int_defined_bits == 0xEAC01000U);

int main() {
    using namespace onix360::gpu;
    int failures = 0;
    const auto check = [&](bool ok, const auto& label) {
        if (!ok) { std::cerr << "FAIL: " << label << '\n'; ++failures; }
    };

    {
        struct InterruptProbe { std::size_t calls{0U}; };
        const auto request = [](void* opaque) noexcept {
            ++static_cast<InterruptProbe*>(opaque)->calls;
        };
        auto live_gpu_storage = std::make_unique<XenosCommandProcessor>();
        auto& live_gpu = *live_gpu_storage;
        auto staged_gpu_storage = std::make_unique<XenosCommandProcessor>();
        auto& staged_gpu = *staged_gpu_storage;
        InterruptProbe live_probe{};
        live_gpu.set_interrupt_request(request, &live_probe);
        auto pending_snapshot = live_gpu.capture_snapshot();
        pending_snapshot.interrupt_enabled = true;
        pending_snapshot.interrupt_pending = true;
        check(staged_gpu.restore_snapshot(pending_snapshot),
              "stages pending GPU interrupt snapshot");
        live_gpu.swap_snapshot_state(staged_gpu);
        check(live_probe.calls == 0U && live_gpu.interrupt_enabled() &&
              live_gpu.interrupt_pending(),
              "GPU snapshot publication preserves callback without delivering IRQ mid-commit");
        check(live_gpu.request_interrupt() && live_probe.calls == 1U,
              "live GPU callback remains wired after snapshot-state swap");
    }
    std::vector<std::uint32_t> small_idle_scratch;
    small_idle_scratch.reserve(4U);
    const auto small_capacity = small_idle_scratch.capacity();
    check(!trim_idle_scratch(small_idle_scratch, 16U) &&
          small_idle_scratch.capacity() == small_capacity,
          "keeps idle scratch at or below its byte retention limit");
    std::vector<std::uint32_t> oversized_idle_scratch;
    oversized_idle_scratch.reserve(8U);
    check(trim_idle_scratch(oversized_idle_scratch, 16U) &&
          oversized_idle_scratch.empty() &&
          oversized_idle_scratch.capacity() == 0U,
          "releases oversized empty scratch capacity");
    std::vector<std::uint32_t> active_oversized_scratch(5U, 7U);
    active_oversized_scratch.reserve(8U);
    const auto active_capacity = active_oversized_scratch.capacity();
    check(!trim_idle_scratch(active_oversized_scratch, 16U) &&
          active_oversized_scratch.size() == 5U &&
          active_oversized_scratch.capacity() == active_capacity,
          "never trims a nonempty scratch buffer even above the limit");

    {
        std::vector<std::uint32_t> ordered{1U, 1U, 2U, 2U, 3U};
        check(prepare_sorted_unique_vertex_indices(ordered) &&
              ordered == std::vector<std::uint32_t>{1U, 2U, 3U},
              "ordered vertex indices compact adjacent duplicates in one pass");
        std::vector<std::uint32_t> unordered{3U, 3U, 1U, 2U, 1U};
        check(!prepare_sorted_unique_vertex_indices(unordered) &&
              unordered == std::vector<std::uint32_t>{1U, 2U, 3U},
              "unordered vertex indices sort compacted values and remove separated duplicates");
        std::vector<std::uint32_t> repeated{7U, 7U, 7U, 7U};
        check(prepare_sorted_unique_vertex_indices(repeated) &&
              repeated == std::vector<std::uint32_t>{7U},
              "all-equal vertex indices reduce to one unique entry");
        std::vector<std::uint32_t> empty;
        check(prepare_sorted_unique_vertex_indices(empty) && empty.empty(),
              "empty vertex index sequence remains empty");
        std::vector<std::uint32_t> singleton{9U};
        check(prepare_sorted_unique_vertex_indices(singleton) &&
              singleton == std::vector<std::uint32_t>{9U},
              "single vertex index remains unchanged");
    }
    XenosVertexPipeline::Layout validated_layout{};
    validated_layout.element_count=1U;
    validated_layout.position_element=0U;
    validated_layout.elements[0]=VertexElement{
        0U,0U,VertexElementFormat::Float32x4};
    validated_layout.streams[0]=VertexStream{0x1000U,16U,1U,0U};
    std::array<float,4> vertex_words{0.25F,-0.5F,0.75F,1.0F};
    const auto read_vertex_word=[](void* context,std::uint32_t address,
                                   std::uint32_t& value) noexcept {
        if(address<0x1000U||address>=0x1010U||
           ((address-0x1000U)&3U)!=0U)return false;
        const auto* words=static_cast<const std::array<float,4>*>(context);
        value=std::bit_cast<std::uint32_t>(
            (*words)[(address-0x1000U)/4U]);
        return true;
    };
    GuestVertex checked_fetch{},validated_fetch{};
    const bool checked_fetch_ok=XenosVertexPipeline::fetch(
        validated_layout,0U,read_vertex_word,
        &vertex_words,checked_fetch);
    const bool validated_fetch_ok=XenosVertexPipeline::valid(validated_layout)&&
        XenosVertexPipeline::fetch_validated(
            validated_layout,0U,read_vertex_word,
            &vertex_words,validated_fetch);
    check(checked_fetch_ok&&validated_fetch_ok&&
          checked_fetch.position==validated_fetch.position&&
          checked_fetch.has_position==validated_fetch.has_position,
          "validated vertex fetch matches the checked public fetch path");
    ClipVertex checked_transform{},validated_transform{};
    const bool checked_transform_ok=XenosVertexPipeline::transform(
        validated_layout,checked_fetch,checked_transform);
    const bool validated_transform_ok=XenosVertexPipeline::transform_validated(
        validated_layout,validated_fetch,validated_transform);
    check(checked_transform_ok&&validated_transform_ok&&
          checked_transform.x==validated_transform.x&&
          checked_transform.y==validated_transform.y&&
          checked_transform.z==validated_transform.z&&
          checked_transform.w==validated_transform.w,
          "validated vertex transform matches the checked public transform path");

    auto screen_layout=validated_layout;
    screen_layout.viewport_x=13;
    screen_layout.viewport_y=29;
    screen_layout.viewport_width=640U;
    screen_layout.viewport_height=480U;
    screen_layout.depth_min=0.125F;
    screen_layout.depth_max=0.875F;
    XenosVertexPipeline::ScreenTransform prepared_screen_transform{};
    const ClipVertex screen_clip{0.3125F,-0.4375F,0.625F,1.25F};
    std::array<float,3> checked_screen{},prepared_screen{};
    check(XenosVertexPipeline::make_screen_transform(
              screen_layout,prepared_screen_transform)&&
          XenosVertexPipeline::to_screen(
              screen_layout,screen_clip,checked_screen)&&
          XenosVertexPipeline::to_screen(
              prepared_screen_transform,screen_clip,prepared_screen)&&
          checked_screen==prepared_screen,
          "precomputed viewport transform preserves screen coordinates exactly");

    const std::array<ClipVertex,3> inside_triangle{{
        ClipVertex{-0.5F,-0.5F,0.25F,1.0F},
        ClipVertex{ 0.5F,-0.5F,0.25F,1.0F},
        ClipVertex{ 0.0F, 0.5F,0.25F,1.0F}}};
    std::array<ClipVertex,9> clipped_triangle{};
    std::size_t clipped_triangle_count=99U;
    check(XenosVertexPipeline::clip_triangle(
              inside_triangle,clipped_triangle,clipped_triangle_count)&&
          clipped_triangle_count==3U&&
          clipped_triangle[0].x==inside_triangle[0].x&&
          clipped_triangle[1].y==inside_triangle[1].y&&
          clipped_triangle[2].z==inside_triangle[2].z,
          "trivially accepts an inside triangle without changing vertices");
    const std::array<ClipVertex,3> outside_triangle{{
        ClipVertex{2.0F,0.0F,0.5F,1.0F},
        ClipVertex{3.0F,0.5F,0.5F,1.0F},
        ClipVertex{2.5F,-0.5F,0.5F,1.0F}}};
    clipped_triangle_count=99U;
    check(XenosVertexPipeline::clip_triangle(
              outside_triangle,clipped_triangle,clipped_triangle_count)&&
          clipped_triangle_count==0U,
          "trivially rejects a triangle outside a common clip plane");
    ClipVertex line_a{},line_b{},line_out_a{},line_out_b{};
    bool line_visible=false;
    check(XenosVertexPipeline::clip_line(
              inside_triangle[0],inside_triangle[1],
              line_out_a,line_out_b,line_visible)&&line_visible&&
          line_out_a.x==inside_triangle[0].x&&
          line_out_b.y==inside_triangle[1].y,
          "trivially accepts an inside line without interpolation");
    check(XenosVertexPipeline::clip_line(
              outside_triangle[0],outside_triangle[1],
              line_out_a,line_out_b,line_visible)&&!line_visible,
          "trivially rejects a line outside a common clip plane");

    // The CP interrupt register map and basic mask/status/ack behavior are
    // covered here using public Yamato field definitions and driver patterns;
    // this is not yet hardware validation of Xenos event-source generation.
    auto irq_register_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& irq_register_gpu = *irq_register_gpu_storage;
    const auto irq_read_register = [&](std::uint16_t index) {
        const auto address = XenosCommandProcessor::mmio_base +
            static_cast<std::uint32_t>(index) * 4U;
        std::array<std::uint8_t, 4> bytes{};
        (void)irq_register_gpu.read_mmio(address, bytes);
        return (static_cast<std::uint32_t>(bytes[0]) << 24U) |
               (static_cast<std::uint32_t>(bytes[1]) << 16U) |
               (static_cast<std::uint32_t>(bytes[2]) << 8U) |
               static_cast<std::uint32_t>(bytes[3]);
    };
    const auto irq_write_register = [&](std::uint16_t index, std::uint32_t value) {
        const auto address = XenosCommandProcessor::mmio_base +
            static_cast<std::uint32_t>(index) * 4U;
        const std::array<std::uint8_t, 4> bytes{
            static_cast<std::uint8_t>(value >> 24U),
            static_cast<std::uint8_t>(value >> 16U),
            static_cast<std::uint8_t>(value >> 8U),
            static_cast<std::uint8_t>(value)};
        return irq_register_gpu.write_mmio(address, bytes);
    };
    check(irq_write_register(XenosCommandProcessor::cp_int_cntl_index,
                             XenosCommandProcessor::cp_int_rb_bit |
                             0x00000001U) &&
          irq_read_register(XenosCommandProcessor::cp_int_cntl_index) ==
              XenosCommandProcessor::cp_int_rb_bit,
          "CP_INT_CNTL retains documented mask bits and filters reserved bits");
    check(irq_write_register(XenosCommandProcessor::cp_int_status_index,
                             XenosCommandProcessor::cp_int_ib1_bit) &&
          irq_read_register(XenosCommandProcessor::cp_int_status_index) == 0U,
          "guest writes cannot directly modify hardware-produced CP_INT_STATUS");
    check(irq_register_gpu.raise_cp_interrupt(XenosCommandProcessor::cp_int_rb_bit) &&
          irq_read_register(XenosCommandProcessor::cp_int_status_index) ==
              XenosCommandProcessor::cp_int_rb_bit &&
          irq_register_gpu.interrupt_pending(),
          "enabled CP source sets status and requests Xenon interrupt");
    check(irq_write_register(XenosCommandProcessor::cp_int_ack_index,
                             XenosCommandProcessor::cp_int_rb_bit) &&
          irq_read_register(XenosCommandProcessor::cp_int_status_index) == 0U &&
          irq_register_gpu.interrupt_pending(),
          "CP_INT_ACK clears GPU source status without clearing Xenon's external IRQ latch");
    check(irq_write_register(XenosCommandProcessor::cp_int_ack_index,
                             XenosCommandProcessor::cp_int_rb_bit) &&
          irq_read_register(XenosCommandProcessor::cp_int_status_index) == 0U &&
          irq_register_gpu.interrupt_pending(),
          "repeated CP_INT_ACK is idempotent and leaves the external Xenon IRQ latch untouched");
    auto irq_unknown_source_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& irq_unknown_source_gpu = *irq_unknown_source_gpu_storage;
    check(!irq_unknown_source_gpu.raise_cp_interrupt(0x00000001U) &&
          !irq_unknown_source_gpu.interrupt_pending(),
          "unknown CP source bits are discarded without creating status or IRQ");

    auto irq_multi_source_gpu_storage = std::make_unique<XenosCommandProcessor>();

    auto& irq_multi_source_gpu = *irq_multi_source_gpu_storage;
    const auto multi_status_address = XenosCommandProcessor::mmio_base +
        static_cast<std::uint32_t>(
            XenosCommandProcessor::cp_int_status_index) * 4U;
    std::array<std::uint8_t, 4> multi_status_bytes{};
    check(irq_multi_source_gpu.write_register(
              XenosCommandProcessor::cp_int_cntl_index,
              XenosCommandProcessor::cp_int_rb_bit |
              XenosCommandProcessor::cp_int_ib1_bit) &&
          irq_multi_source_gpu.raise_cp_interrupt(
              XenosCommandProcessor::cp_int_rb_bit |
              XenosCommandProcessor::cp_int_ib1_bit) &&
          irq_multi_source_gpu.write_register(
              XenosCommandProcessor::cp_int_ack_index,
              XenosCommandProcessor::cp_int_rb_bit) &&
          irq_multi_source_gpu.read_mmio(
              multi_status_address, multi_status_bytes) &&
          multi_status_bytes[0] == 0x40U &&
          irq_multi_source_gpu.interrupt_pending(),
          "CP_INT_ACK clears only selected source when multiple CP causes are pending");
    auto irq_mask_late_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& irq_mask_late_gpu = *irq_mask_late_gpu_storage;
    const auto late_status_address = XenosCommandProcessor::mmio_base +
        static_cast<std::uint32_t>(
            XenosCommandProcessor::cp_int_status_index) * 4U;
    std::array<std::uint8_t, 4> late_status_bytes{};
    check(irq_mask_late_gpu.raise_cp_interrupt(
              XenosCommandProcessor::cp_int_ib1_bit) &&
          !irq_mask_late_gpu.interrupt_pending() &&
          irq_mask_late_gpu.read_mmio(late_status_address, late_status_bytes) &&
          late_status_bytes[0] == 0x40U &&
          late_status_bytes[1] == 0U && late_status_bytes[2] == 0U &&
          late_status_bytes[3] == 0U,
          "masked CP source remains recorded without requesting an IRQ");
    const auto late_cntl_address = XenosCommandProcessor::mmio_base +
        static_cast<std::uint32_t>(
            XenosCommandProcessor::cp_int_cntl_index) * 4U;
    const std::array<std::uint8_t, 4> late_cntl_bytes{0x40U, 0U, 0U, 0U};
    check(irq_mask_late_gpu.write_mmio(late_cntl_address, late_cntl_bytes) &&
          irq_mask_late_gpu.interrupt_pending(),
          "enabling a previously pending CP source requests the Xenon IRQ");

    const auto irq_partial_write_preserves_lanes =
        [&](std::uint16_t index, std::uint32_t initial,
            std::uint32_t expected, std::uint8_t byte_offset,
            std::uint8_t replacement) {
            const auto address = XenosCommandProcessor::mmio_base +
                static_cast<std::uint32_t>(index) * 4U;
            const std::array<std::uint8_t, 4> initial_bytes{
                static_cast<std::uint8_t>(initial >> 24U),
                static_cast<std::uint8_t>(initial >> 16U),
                static_cast<std::uint8_t>(initial >> 8U),
                static_cast<std::uint8_t>(initial)};
            const std::array<std::uint8_t, 1> replacement_byte{replacement};
            std::array<std::uint8_t, 4> readback{};
            const auto expected_bytes = std::array<std::uint8_t, 4>{
                static_cast<std::uint8_t>(expected >> 24U),
                static_cast<std::uint8_t>(expected >> 16U),
                static_cast<std::uint8_t>(expected >> 8U),
                static_cast<std::uint8_t>(expected)};
            return irq_register_gpu.write_mmio(address, initial_bytes) &&
                   irq_register_gpu.write_mmio(
                       address + byte_offset, replacement_byte) &&
                   irq_register_gpu.read_mmio(address, readback) &&
                   readback == expected_bytes;
        };
    check(irq_partial_write_preserves_lanes(
              XenosCommandProcessor::cp_int_cntl_index, 0U,
              XenosCommandProcessor::cp_int_rb_bit, 0U, 0x80U),
          "CP_INT_CNTL partial-byte write updates only the selected mask lane");
    check(irq_partial_write_preserves_lanes(
              XenosCommandProcessor::cp_int_status_index, 0U,
              0U, 3U, 0xBBU),
          "guest partial-byte writes leave hardware-produced CP_INT_STATUS unchanged");

    struct InterruptRestoreProbe { std::uint32_t requests{0U}; };
    InterruptRestoreProbe interrupt_restore_probe{};
    auto irq_snapshot_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& irq_snapshot_gpu = *irq_snapshot_gpu_storage;
    irq_snapshot_gpu.set_interrupt_request(
        +[](void* opaque) noexcept {
            ++static_cast<InterruptRestoreProbe*>(opaque)->requests;
        }, &interrupt_restore_probe);
    XenosCommandProcessor::Snapshot irq_snapshot{};
    check(irq_snapshot_gpu.write_register(
              XenosCommandProcessor::cp_int_cntl_index,
              XenosCommandProcessor::cp_int_rb_bit) &&
          irq_snapshot_gpu.raise_cp_interrupt(
              XenosCommandProcessor::cp_int_rb_bit) &&
          irq_snapshot_gpu.capture_snapshot(irq_snapshot) &&
          interrupt_restore_probe.requests == 1U,
          "capture CP source and Xenon IRQ bridge state");
    std::array<std::uint32_t, 1> restored_irq_status{};
    check(irq_snapshot_gpu.write_register(
              XenosCommandProcessor::cp_int_ack_index,
              XenosCommandProcessor::cp_int_rb_bit) &&
          irq_snapshot_gpu.acknowledge_interrupt() &&
          irq_snapshot_gpu.write_register(
              XenosCommandProcessor::cp_int_cntl_index, 0U) &&
          irq_snapshot_gpu.restore_snapshot(irq_snapshot) &&
          irq_snapshot_gpu.interrupt_enabled() &&
          irq_snapshot_gpu.interrupt_pending() &&
          irq_snapshot_gpu.read_register_range(
              XenosCommandProcessor::cp_int_status_index,
              restored_irq_status) &&
          restored_irq_status[0] == XenosCommandProcessor::cp_int_rb_bit &&
          interrupt_restore_probe.requests == 2U,
          "restore reinstates CP source mask, status and reissues pending Xenon IRQ");
    const std::array<std::uint8_t, 1> rb_ack_byte{0x80U};
    check(irq_register_gpu.raise_cp_interrupt(XenosCommandProcessor::cp_int_rb_bit) &&
          irq_register_gpu.write_mmio(
              XenosCommandProcessor::mmio_base +
                  static_cast<std::uint32_t>(XenosCommandProcessor::cp_int_ack_index) * 4U,
              rb_ack_byte) &&
          irq_read_register(XenosCommandProcessor::cp_int_status_index) == 0U,
          "CP_INT_ACK partial-byte write acknowledges the selected GPU source");

    struct PhysicalWriteProbe {
        std::uint32_t writes{0U};
        std::uint32_t last_address{0U};
    } physical_write_probe{};
    auto physical_write_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& physical_write_processor = *physical_write_processor_storage;
    physical_write_processor.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* probe = static_cast<PhysicalWriteProbe*>(context);
            ++probe->writes;
            probe->last_address = address;
            return true;
        }, &physical_write_probe);
    const std::array<std::uint32_t, 4> wrapping_mem_write{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0xFFFFFFFCU, 0x11223344U, 0x55667788U};
    check(!physical_write_processor.execute_stream(wrapping_mem_write) &&
          physical_write_probe.writes == 0U,
          "rejects a wrapping PM4 memory-write range before any physical write");
    const std::array<std::uint32_t, 3> final_dword_mem_write{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0xFFFFFFFCU, 0xAABBCCDDU};
    check(physical_write_processor.execute_stream(final_dword_mem_write) &&
          physical_write_probe.writes == 1U &&
          physical_write_probe.last_address == 0xFFFFFFFCU,
          "accepts a single PM4 memory write at the final aligned physical DWORD");

    const std::array<std::uint32_t, 4> multi_dword_without_range_callback{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_mem_write_opcode << 8U),
        0x1000U, 0x11223344U, 0x55667788U};
    check(!physical_write_processor.execute_stream(
              multi_dword_without_range_callback) &&
          physical_write_probe.writes == 1U &&
          physical_write_probe.last_address == 0xFFFFFFFCU,
          "rejects multi-DWORD PM4 write without atomic range callback before any scalar write");

    const std::array<std::uint32_t, 8> stream{
        (0U << 30U) | (1U << 16U) | 0x123U, 0xAABBCCDDU, 0x01020304U,
        (2U << 30U),
        (3U << 30U) | (1U << 16U) | (0x4AU << 8U) | 1U,
        0x11111111U, 0x22222222U,
        (1U << 30U)
    };
    std::size_t cursor = 0;
    Pm4PacketView packet{};
    auto processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& processor = *processor_storage;
    // The memory-aware overload must enforce the same primary-stream bound
    // as the memory-less path before invoking any guest-memory callback.
    std::vector<std::uint32_t> oversized_memory_stream(
        XenosCommandProcessor::maximum_command_stream_dwords + 1U, 0x80000000U);
    bool oversized_stream_read_called = false;
    const auto oversized_stream_reader = [&oversized_stream_read_called](
        std::uint64_t, std::uint32_t&) noexcept {
        oversized_stream_read_called = true;
        return true;
    };
    check(!processor.execute_stream(oversized_memory_stream,
                                    oversized_stream_reader) &&
          !oversized_stream_read_called,
          "rejects oversized memory-aware primary stream before dispatch");
    const auto initial_memory_usage = processor.memory_usage();
    check(initial_memory_usage.used_bytes >= 0x8000U * sizeof(std::uint32_t) &&
          initial_memory_usage.reserved_bytes >= initial_memory_usage.used_bytes &&
          initial_memory_usage.buffer_count >= 20U &&
          initial_memory_usage.retained_slack_bytes() ==
              initial_memory_usage.reserved_bytes - initial_memory_usage.used_bytes,
          "reports command-processor vector usage and retained capacity");
    auto framebuffer_memory_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& framebuffer_memory_processor = *framebuffer_memory_processor_storage;
    check(framebuffer_memory_processor.configure_framebuffer(2U, 2U),
          "configures tiny framebuffer for memory accounting test");
    const auto framebuffer_memory_usage =
        framebuffer_memory_processor.memory_usage();
    check(framebuffer_memory_usage.used_bytes >=
              0x8000U * sizeof(std::uint32_t) +
              4U * sizeof(std::uint32_t) + 4U * sizeof(float) &&
          framebuffer_memory_usage.buffer_count >= 23U,
          "includes framebuffer color and depth buffers in GPU memory accounting");
    auto fragment_reuse_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& fragment_reuse_processor = *fragment_reuse_processor_storage;
    using FragmentFlow = XenosShaderProgram::FlowInstruction;
    using FragmentInstruction = XenosShaderProgram::Instruction;
    std::vector<FragmentFlow> reusable_fragment_flow(1U);
    reusable_fragment_flow[0].opcode=XenosShaderProgram::FlowOpcode::End;
    std::vector<FragmentInstruction> reusable_fragment_alu(1U);
    reusable_fragment_alu[0].opcode=XenosShaderProgram::Opcode::Mov;
    const auto* incoming_fragment_flow=reusable_fragment_flow.data();
    const auto* incoming_fragment_alu=reusable_fragment_alu.data();
    check(fragment_reuse_processor.install_fragment_control_flow_program_reusing(
              reusable_fragment_flow,reusable_fragment_alu,
              XenosShaderProgram::State{})&&
          reusable_fragment_flow.empty()&&reusable_fragment_alu.empty()&&
          fragment_reuse_processor.memory_usage().used_bytes>=
              0x8000U*sizeof(std::uint32_t),
          "installs completed fragment buffers by ownership transfer");
    reusable_fragment_flow.resize(1U);
    reusable_fragment_alu.resize(1U);
    check(fragment_reuse_processor.install_fragment_control_flow_program_reusing(
              reusable_fragment_flow,reusable_fragment_alu,
              XenosShaderProgram::State{})&&
          reusable_fragment_flow.data()==incoming_fragment_flow&&
          reusable_fragment_alu.data()==incoming_fragment_alu,
          "repeated fragment installation recycles the previous active buffers");
    const auto invalid_fragment_flow_size=reusable_fragment_flow.size();
    reusable_fragment_flow.clear();
    check(!fragment_reuse_processor.install_fragment_control_flow_program_reusing(
              reusable_fragment_flow,reusable_fragment_alu,
              XenosShaderProgram::State{})&&
          reusable_fragment_alu.size()==1U,
          "failed fragment installation leaves active program storage untouched");
    reusable_fragment_flow.resize(invalid_fragment_flow_size);

    auto texture_memory_processor_storage = std::make_unique<XenosCommandProcessor>();

    auto& texture_memory_processor = *texture_memory_processor_storage;
    const auto read_texture_memory = [](void*, std::uint32_t,
                                        std::uint32_t& value) noexcept {
        value = 0xFFFFFFFFU;
        return true;
    };
    XenosTexture::Sampler texture_sampler{};
    check(texture_memory_processor.configure_texture_binding(
              0U, texture_sampler, read_texture_memory, nullptr) &&
          texture_memory_processor.configure_texture_level(
              0U, XenosTexture::Format::RGBA8, 0x1000U,
              1U, 1U, 4U, 1U),
          "configures one small owned texture binding");
    const auto texture_memory_usage = texture_memory_processor.memory_usage();
    check(texture_memory_usage.configured_texture_count == 1U &&
          texture_memory_usage.guest_texture_bytes == 4U,
          "reports configured texture count and guest footprint separately from host RAM");
    check(texture_memory_processor.configure_texture_binding(
              1U, texture_sampler, read_texture_memory, nullptr),
          "configures second texture slot without allocating guest texture storage");
    const auto second_texture_memory_usage = texture_memory_processor.memory_usage();
    check(second_texture_memory_usage.configured_texture_count == 1U &&
          second_texture_memory_usage.guest_texture_bytes == 4U,
          "unconfigured texture slots do not inflate texture footprint accounting");
    auto indirect_memory_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_memory_processor = *indirect_memory_processor_storage;
    const auto read_indirect_stream = [](void*, std::uint32_t address,
                                         std::uint32_t& value) noexcept {
        if (address != 0x2000U) return false;
        value = 0x80000000U;
        return true;
    };
    indirect_memory_processor.set_physical_read(read_indirect_stream, nullptr);
    const std::array<std::uint32_t, 3> indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x2000U, 1U};
    const auto indirect_before = indirect_memory_processor.memory_usage();
    check(indirect_memory_processor.execute_stream(indirect_submission),
          "executes a one-DWORD indirect command stream");
    const auto indirect_after_first = indirect_memory_processor.memory_usage();
    check(indirect_after_first.reserved_bytes >=
              indirect_before.reserved_bytes + sizeof(std::uint32_t),
          "accounts for retained indirect-buffer staging capacity");
    check(indirect_memory_processor.execute_stream(indirect_submission),
          "executes the same indirect command stream again");
    const auto indirect_after_second = indirect_memory_processor.memory_usage();
    check(indirect_after_second.reserved_bytes ==
              indirect_after_first.reserved_bytes,
          "reuses indirect-buffer staging capacity on subsequent submissions");
    // A malformed trailing packet must be rejected before an earlier
    // EVENT_WRITE_SHD can commit, so retrying the parent cannot duplicate it.
    struct IndirectPreflightState {
        std::array<std::uint32_t, 5> words{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x7100U, 0xC0DEC0DEU, 0xFFFFFFFFU};
        std::size_t event_writes{0U};
    } indirect_preflight_state{};
    auto indirect_preflight_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_preflight_processor = *indirect_preflight_processor_storage;
    indirect_preflight_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* state = static_cast<IndirectPreflightState*>(context);
            if (address < 0x7000U || address >= 0x7014U ||
                (address & 3U) != 0U) return false;
            value = state->words[(address - 0x7000U) / 4U];
            return true;
        }, &indirect_preflight_state);
    indirect_preflight_processor.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* state = static_cast<IndirectPreflightState*>(context);
            if (address != 0x7100U) return false;
            ++state->event_writes;
            return true;
        }, &indirect_preflight_state);
    const std::array<std::uint32_t, 3> indirect_preflight_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x7000U, 5U};
    check(!indirect_preflight_processor.execute_stream(
              indirect_preflight_submission) &&
          indirect_preflight_state.event_writes == 0U,
          "indirect preflight rejects malformed tail before committing event side effects");

    // Invalid nested-indirect descriptors are caught during the
    // structural pass, before earlier parent commands can commit.
    struct InvalidNestedDescriptorState {
        std::array<std::uint32_t, 7> words{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x7200U, 0xBAD0BAD0U,
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x7300U, 0U};
        std::size_t event_writes{0U};
    } invalid_nested_state{};
    auto invalid_nested_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& invalid_nested_processor = *invalid_nested_processor_storage;
    invalid_nested_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* state = static_cast<InvalidNestedDescriptorState*>(context);
            if (address < 0x7400U || address >= 0x741CU ||
                (address & 3U) != 0U) return false;
            value = state->words[(address - 0x7400U) / 4U];
            return true;
        }, &invalid_nested_state);
    invalid_nested_processor.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* state = static_cast<InvalidNestedDescriptorState*>(context);
            if (address != 0x7200U) return false;
            ++state->event_writes;
            return true;
        }, &invalid_nested_state);
    const std::array<std::uint32_t, 3> invalid_nested_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x7400U, 7U};
    check(!invalid_nested_processor.execute_stream(
              invalid_nested_submission) &&
          invalid_nested_state.event_writes == 0U,
          "indirect preflight rejects invalid nested descriptor before parent side effects");

    // The child stream itself must be decoded during preflight, not only
    // its descriptor. A malformed child tail must not follow a committed
    // parent EVENT_WRITE_SHD.
    struct MalformedNestedStreamState {
        std::array<std::uint32_t, 7> parent{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x7200U, 0xFACE1234U,
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x7500U, 1U};
        std::size_t event_writes{0U};
        std::size_t child_reads{0U};
    } malformed_nested_state{};
    auto malformed_nested_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& malformed_nested_processor = *malformed_nested_processor_storage;
    malformed_nested_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* state = static_cast<MalformedNestedStreamState*>(context);
            if (address >= 0x7600U && address < 0x761CU &&
                (address & 3U) == 0U) {
                value = state->parent[(address - 0x7600U) / 4U];
                return true;
            }
            if (address == 0x7500U) {
                ++state->child_reads;
                value = 0xFFFFFFFFU; // Type-3 packet declares absent payload.
                return true;
            }
            return false;
        }, &malformed_nested_state);
    malformed_nested_processor.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* state = static_cast<MalformedNestedStreamState*>(context);
            if (address != 0x7200U) return false;
            ++state->event_writes;
            return true;
        }, &malformed_nested_state);
    const std::array<std::uint32_t, 3> malformed_nested_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x7600U, 7U};
    check(!malformed_nested_processor.execute_stream(
              malformed_nested_submission) &&
          malformed_nested_state.event_writes == 0U &&
          malformed_nested_state.child_reads == 1U,
          "recursive preflight decodes child contents before parent side effects");

    // A parent indirect stream contains a child indirect call followed
    // by another packet. The child uses a separate recursion-level buffer;
    // the trailing parent packet proves the parent cursor/data survived it.
    struct NestedIndirectMemory {
        std::array<std::uint32_t, 4> parent{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x5000U, 1U, 0x80000000U};
        std::uint32_t reads{0U};
    } nested_indirect_memory{};
    auto nested_indirect_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& nested_indirect_processor = *nested_indirect_processor_storage;
    const auto read_nested_indirect = [](void* context, std::uint32_t address,
                                         std::uint32_t& value) noexcept {
        auto* memory = static_cast<NestedIndirectMemory*>(context);
        ++memory->reads;
        if (address >= 0x4000U && address < 0x4010U) {
            value = memory->parent[(address - 0x4000U) / 4U];
            return true;
        }
        if (address == 0x5000U) {
            value = 0x80000000U;
            return true;
        }
        return false;
    };
    nested_indirect_processor.set_physical_read(
        read_nested_indirect, &nested_indirect_memory);
    const std::array<std::uint32_t, 3> nested_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x4000U, 4U};
    check(nested_indirect_processor.execute_stream(nested_indirect_submission) &&
          nested_indirect_memory.reads == 5U,
          "reuses the staged parent and executes the cached child without a second guest read");
    const auto nested_indirect_usage =
        nested_indirect_processor.memory_usage();
    check(nested_indirect_usage.reserved_bytes >=
              nested_indirect_usage.used_bytes + 2U * sizeof(std::uint32_t),
          "retains separate parent and child indirect staging allocations");

    // A transient child-buffer read fault must clear both staging levels;
    // retrying the top-level submission must execute the child and resume
    // the parent's trailing NOP without reusing stale partial data.
    struct NestedIndirectRetryMemory {
        std::array<std::uint32_t, 4> parent{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x6000U, 1U, 0x80000000U};
        std::uint32_t reads{0U};
        bool fail_child_once{true};
    } nested_retry_memory{};
    auto nested_retry_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& nested_retry_processor = *nested_retry_processor_storage;
    const auto read_nested_retry = [](void* context, std::uint32_t address,
                                      std::uint32_t& value) noexcept {
        auto* memory = static_cast<NestedIndirectRetryMemory*>(context);
        ++memory->reads;
        if (address >= 0x4000U && address < 0x4010U) {
            value = memory->parent[(address - 0x4000U) / 4U];
            return true;
        }
        if (address == 0x6000U) {
            if (memory->fail_child_once) {
                memory->fail_child_once = false;
                return false;
            }
            value = 0x80000000U;
            return true;
        }
        return false;
    };
    nested_retry_processor.set_physical_read(read_nested_retry,
                                              &nested_retry_memory);
    const std::array<std::uint32_t, 3> nested_retry_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x4000U, 4U};
    const auto nested_retry_before_usage = nested_retry_processor.memory_usage();
    check(!nested_retry_processor.execute_stream(nested_retry_submission) &&
          nested_retry_memory.reads == 5U,
          "nested child read fault rejects submission after staging parent");
    const auto nested_retry_failed_usage =
        nested_retry_processor.memory_usage();
    check(nested_retry_failed_usage.used_bytes ==
              nested_retry_before_usage.used_bytes &&
          nested_retry_failed_usage.reserved_bytes >=
              nested_retry_before_usage.reserved_bytes +
                  2U * sizeof(std::uint32_t),
          "nested read failure clears logical staging sizes and retains both buffers");
    check(nested_retry_processor.execute_stream(nested_retry_submission) &&
          nested_retry_memory.reads == 10U,
          "nested indirect submission succeeds after transient child read fault");
    const auto nested_retry_success_usage =
        nested_retry_processor.memory_usage();
    check(nested_retry_success_usage.reserved_bytes >=
              nested_retry_failed_usage.reserved_bytes &&
          nested_retry_success_usage.used_bytes ==
              nested_retry_failed_usage.used_bytes,
          "nested retry reuses retained staging without stale logical contents");

    // The implementation allows eight indirect recursion levels (0..7)
    // and rejects a ninth before attempting to fetch that level.
    struct IndirectDepthMemory {
        std::array<std::array<std::uint32_t, 3>, 9> levels{};
        std::uint32_t reads{0U};
        std::size_t level_count{0U};
    };
    const auto make_indirect_depth_memory = [](std::size_t levels) {
        IndirectDepthMemory memory{};
        memory.level_count = levels;
        for (std::size_t i = 0U; i < levels; ++i) {
            if (i + 1U < levels) {
                memory.levels[i][0] = (3U << 30U) | (1U << 16U) |
                    (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U);
                memory.levels[i][1] = 0x4000U +
                    static_cast<std::uint32_t>(i + 1U) * 0x100U;
                memory.levels[i][2] = (i + 2U < levels) ? 3U : 1U;
            } else {
                memory.levels[i][0] = 0x80000000U;
            }
        }
        return memory;
    };
    const auto read_indirect_depth = [](void* context, std::uint32_t address,
                                        std::uint32_t& value) noexcept {
        auto* memory = static_cast<IndirectDepthMemory*>(context);
        if (address < 0x4000U) return false;
        const auto offset = address - 0x4000U;
        const auto level = static_cast<std::size_t>(offset / 0x100U);
        const auto word = static_cast<std::size_t>((offset % 0x100U) / 4U);
        if ((address & 3U) != 0U || level >= memory->level_count ||
            word >= (level + 1U == memory->level_count ? 1U : 3U))
            return false;
        ++memory->reads;
        value = memory->levels[level][word];
        return true;
    };
    auto eight_level_memory = make_indirect_depth_memory(8U);
    auto eight_level_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& eight_level_processor = *eight_level_processor_storage;
    eight_level_processor.set_physical_read(read_indirect_depth,
                                             &eight_level_memory);
    const std::array<std::uint32_t, 3> depth_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x4000U, 3U};
    const bool eight_level_result =
        eight_level_processor.execute_stream(depth_submission);
    if (!eight_level_result || eight_level_memory.reads != 22U) {
        std::cerr << "eight-level IB diagnostic: result=" << eight_level_result
                  << ", reads=" << eight_level_memory.reads << '\n';
    }
    check(eight_level_result && eight_level_memory.reads == 22U,
          "accepts the maximum eight nested indirect-buffer levels");
    auto nine_level_memory = make_indirect_depth_memory(9U);
    auto nine_level_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& nine_level_processor = *nine_level_processor_storage;
    nine_level_processor.set_physical_read(read_indirect_depth,
                                            &nine_level_memory);
    check(!nine_level_processor.execute_stream(depth_submission) &&
          nine_level_memory.reads == 24U,
          "rejects a ninth indirect-buffer level before reading it");

    // Exercise retained capacity across all recursion levels with alternating
    // stream sizes. Each parent invokes the next level, then executes NOPs;
    // changing the size profile forces several levels to grow on later rounds.
    struct AlternatingIndirectMemory {
        std::array<std::vector<std::uint32_t>, 8> levels;
        std::uint32_t reads{0U};
    } alternating_indirect_memory{};
    const auto read_alternating_indirect = [](
        void* context, std::uint32_t address, std::uint32_t& value) noexcept {
        auto* memory = static_cast<AlternatingIndirectMemory*>(context);
        if (address < 0x10000U) return false;
        const auto offset = address - 0x10000U;
        const auto level = static_cast<std::size_t>(offset / 0x1000U);
        const auto byte_index = static_cast<std::size_t>(offset % 0x1000U);
        if (level >= memory->levels.size() || (byte_index & 3U) != 0U)
            return false;
        const auto word = byte_index / 4U;
        if (word >= memory->levels[level].size()) return false;
        value = memory->levels[level][word];
        ++memory->reads;
        return true;
    };
    auto alternating_indirect_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& alternating_indirect_processor = *alternating_indirect_processor_storage;
    alternating_indirect_processor.set_physical_read(
        read_alternating_indirect, &alternating_indirect_memory);
    const auto alternating_indirect_baseline =
        alternating_indirect_processor.memory_usage();
    bool alternating_indirect_ok = true;
    for (std::size_t round = 0U; round < 4U; ++round) {
        for (std::size_t level = 0U; level < 8U; ++level) {
            const auto size = 16U + static_cast<std::uint32_t>(
                ((round + level) % 4U) * 16U);
            auto& words = alternating_indirect_memory.levels[level];
            words.assign(size, 0x80000000U);
            if (level + 1U < 8U) {
                words[0] = (3U << 30U) | (1U << 16U) |
                    (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U);
                words[1] = 0x10000U +
                    static_cast<std::uint32_t>(level + 1U) * 0x1000U;
                words[2] = 16U + static_cast<std::uint32_t>(
                    ((round + level + 1U) % 4U) * 16U);
            }
        }
        alternating_indirect_memory.reads = 0U;
        const std::array<std::uint32_t, 3> alternating_submission{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x10000U,
            16U + static_cast<std::uint32_t>((round % 4U) * 16U)};
        const auto completed = alternating_indirect_processor.execute_stream(
            alternating_submission);
        const auto usage = alternating_indirect_processor.memory_usage();
        alternating_indirect_ok = alternating_indirect_ok && completed &&
            usage.used_bytes == alternating_indirect_baseline.used_bytes &&
            usage.reserved_bytes >= alternating_indirect_baseline.reserved_bytes &&
            usage.reserved_bytes - alternating_indirect_baseline.reserved_bytes <=
                4U * 1024U * 1024U &&
            alternating_indirect_memory.reads > 0U;
    }
    check(alternating_indirect_ok,
          "keeps alternating eight-level indirect staging within the aggregate 4 MiB budget");

    // First populate all recursion levels, then submit a much larger
    // shallow stream. The old deeper capacities are inactive and must be
    // evicted to make room for the new level-zero staging allocation.
    struct IndirectEvictionMemory {
        std::array<std::array<std::uint32_t, 16>, 8> nested{};
        std::uint32_t large_stream_reads{0U};
    } indirect_eviction_memory{};
    for (std::size_t level = 0U; level < 8U; ++level) {
        auto& words = indirect_eviction_memory.nested[level];
        words.fill(0x80000000U);
        if (level + 1U < 8U) {
            words[0] = (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U);
            words[1] = 0x20000U +
                static_cast<std::uint32_t>(level + 1U) * 0x100U;
            words[2] = 16U;
        }
    }
    const auto read_indirect_eviction = [](
        void* context, std::uint32_t address, std::uint32_t& value) noexcept {
        auto* memory = static_cast<IndirectEvictionMemory*>(context);
        if (address >= 0x20000U && address < 0x20800U) {
            const auto offset = address - 0x20000U;
            if ((offset & 3U) != 0U) return false;
            const auto level = static_cast<std::size_t>(offset / 0x100U);
            const auto word = static_cast<std::size_t>((offset % 0x100U) / 4U);
            if (level >= memory->nested.size() || word >= 16U) return false;
            value = memory->nested[level][word];
            return true;
        }
        if (address >= 0x40000U &&
            address < 0x40000U + 900000U * sizeof(std::uint32_t)) {
            if ((address & 3U) != 0U) return false;
            value = 0x80000000U;
            ++memory->large_stream_reads;
            return true;
        }
        return false;
    };
    auto indirect_eviction_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_eviction_processor = *indirect_eviction_processor_storage;
    indirect_eviction_processor.set_physical_read(
        read_indirect_eviction, &indirect_eviction_memory);
    const std::array<std::uint32_t, 3> warm_all_indirect_levels{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x20000U, 16U};
    check(indirect_eviction_processor.execute_stream(warm_all_indirect_levels),
          "warms all eight indirect staging levels before eviction test");
    const auto before_indirect_eviction =
        indirect_eviction_processor.memory_usage();
    const std::array<std::uint32_t, 3> large_shallow_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x40000U, 900000U};
    check(indirect_eviction_processor.execute_stream(
              large_shallow_indirect_submission) &&
          indirect_eviction_memory.large_stream_reads == 900000U,
          "evicts inactive nested staging to admit a large shallow indirect stream");
    const auto after_indirect_eviction =
        indirect_eviction_processor.memory_usage();
    check(after_indirect_eviction.used_bytes == before_indirect_eviction.used_bytes &&
          after_indirect_eviction.reserved_bytes >=
              before_indirect_eviction.reserved_bytes &&
          after_indirect_eviction.reserved_bytes -
              (after_indirect_eviction.used_bytes -
               before_indirect_eviction.used_bytes) <=
              before_indirect_eviction.reserved_bytes + 4U * 1024U * 1024U,
          "large shallow staging leaves logical buffers empty within aggregate accounting budget");

    // Keep a large root-level capacity from a previous submission, then
    // attempt a nested child that cannot fit beside the active ancestor.
    // The rejected child must not allocate; a smaller retry must then work.
    struct IndirectAncestorBudgetMemory {
        bool nested_mode{false};
        std::uint32_t large_reads{0U};
        std::uint32_t child_reads{0U};
        std::uint32_t child_count{200000U};
    } indirect_ancestor_memory{};
    const auto read_indirect_ancestor_budget = [](
        void* context, std::uint32_t address, std::uint32_t& value) noexcept {
        auto* memory = static_cast<IndirectAncestorBudgetMemory*>(context);
        if (!memory->nested_mode && address >= 0x70000U &&
            address < 0x70000U + 900000U * sizeof(std::uint32_t)) {
            value = 0x80000000U;
            ++memory->large_reads;
            return true;
        }
        if (memory->nested_mode && address >= 0x71000U &&
            address < 0x7100CU) {
            const auto index = (address - 0x71000U) / 4U;
            const std::array<std::uint32_t, 3> parent{
                (3U << 30U) | (1U << 16U) |
                    (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
                0x72000U, memory->child_count};
            value = parent[index];
            return true;
        }
        if (memory->nested_mode && address >= 0x72000U &&
            address < 0x72000U +
                static_cast<std::uint64_t>(memory->child_count) * 4U) {
            value = 0x80000000U;
            ++memory->child_reads;
            return true;
        }
        return false;
    };
    auto indirect_ancestor_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_ancestor_processor = *indirect_ancestor_processor_storage;
    indirect_ancestor_processor.set_physical_read(
        read_indirect_ancestor_budget, &indirect_ancestor_memory);
    const std::array<std::uint32_t, 3> warm_large_root_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x70000U, 900000U};
    check(indirect_ancestor_processor.execute_stream(warm_large_root_submission) &&
          indirect_ancestor_memory.large_reads == 900000U,
          "warms a large root indirect staging allocation for ancestor budget test");
    const auto ancestor_budget_before =
        indirect_ancestor_processor.memory_usage();
    indirect_ancestor_memory.nested_mode = true;
    const std::array<std::uint32_t, 3> nested_over_budget_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x71000U, 3U};
    check(!indirect_ancestor_processor.execute_stream(
              nested_over_budget_submission) &&
          indirect_ancestor_memory.child_reads == 0U,
          "rejects nested child that cannot fit beside retained active ancestor capacity");
    const auto ancestor_budget_rejected =
        indirect_ancestor_processor.memory_usage();
    check(ancestor_budget_rejected.used_bytes ==
              ancestor_budget_before.used_bytes &&
          ancestor_budget_rejected.reserved_bytes ==
              ancestor_budget_before.reserved_bytes,
          "over-budget child rejection leaves no logical staging data or new allocation");
    indirect_ancestor_memory.child_count = 64000U;
    check(indirect_ancestor_processor.execute_stream(
              nested_over_budget_submission) &&
          indirect_ancestor_memory.child_reads == 64000U,
          "recovers on a smaller nested retry after aggregate-cap rejection");
    const auto ancestor_budget_recovered =
        indirect_ancestor_processor.memory_usage();
    check(ancestor_budget_recovered.used_bytes ==
              ancestor_budget_before.used_bytes &&
          ancestor_budget_recovered.reserved_bytes <=
              ancestor_budget_before.reserved_bytes + 4U * 1024U * 1024U,
          "successful smaller retry remains within the aggregate retained staging cap");

    struct FailingIndirectMemory {
        std::uint32_t reads{0U};
    } failing_indirect_memory{};
    auto failing_indirect_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& failing_indirect_processor = *failing_indirect_processor_storage;
    const auto fail_second_indirect_read = [](void* context,
                                               std::uint32_t address,
                                               std::uint32_t& value) noexcept {
        auto* memory = static_cast<FailingIndirectMemory*>(context);
        if (address != 0x3000U && address != 0x3004U) return false;
        if (memory->reads++ != 0U) return false;
        value = (3U << 30U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U);
        return true;
    };
    failing_indirect_processor.set_physical_read(
        fail_second_indirect_read, &failing_indirect_memory);
    const std::array<std::uint32_t, 3> failing_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x3000U, 2U};
    const auto failing_indirect_before =
        failing_indirect_processor.memory_usage();
    check(!failing_indirect_processor.execute_stream(
              failing_indirect_submission),
          "rejects indirect buffer when a later guest-memory read fails");
    const auto failing_indirect_after =
        failing_indirect_processor.memory_usage();
    check(failing_indirect_after.used_bytes ==
              failing_indirect_before.used_bytes &&
          failing_indirect_after.reserved_bytes >=
              failing_indirect_before.reserved_bytes + 2U * sizeof(std::uint32_t),
          "failed indirect staging clears logical size but retains reusable capacity");

    // Ring-level IB fetch faults must leave RPTR on the IB packet so a
    // later guest-memory retry can fetch the complete indirect stream.
    auto ring_indirect_retry_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& ring_indirect_retry_gpu = *ring_indirect_retry_gpu_storage;
    constexpr std::uint32_t ring_indirect_base = 0x7400U;
    constexpr std::uint32_t indirect_retry_address = 0x7500U;
    std::array<std::uint32_t, 3> ring_indirect_words{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        indirect_retry_address, 2U};
    std::array<std::uint32_t, 2> indirect_retry_words{
        (3U << 30U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U),
        (3U << 30U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U)};
    std::size_t indirect_retry_reads = 0U;
    bool fail_indirect_retry_once = true;
    check(ring_indirect_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, ring_indirect_base) &&
          ring_indirect_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          ring_indirect_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          ring_indirect_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 3U),
          "configures ring indirect-buffer fetch retry regression");
    const auto read_ring_indirect_retry = [&](std::uint64_t address,
                                               std::uint32_t& value) {
        if (address >= ring_indirect_base &&
            address < ring_indirect_base + ring_indirect_words.size() * 4U) {
            value = ring_indirect_words[(address - ring_indirect_base) / 4U];
            return true;
        }
        if (address < indirect_retry_address ||
            address >= indirect_retry_address + indirect_retry_words.size() * 4U)
            return false;
        ++indirect_retry_reads;
        if (fail_indirect_retry_once && indirect_retry_reads == 2U) {
            fail_indirect_retry_once = false;
            return false;
        }
        value = indirect_retry_words[
            (address - indirect_retry_address) / 4U];
        return true;
    };
    const auto write_ring_indirect_retry = [](std::uint64_t, std::uint32_t) {
        return true;
    };
    check(!ring_indirect_retry_gpu.process_ring_buffer(
              read_ring_indirect_retry, write_ring_indirect_retry) &&
          ring_indirect_retry_gpu.ring_buffer_read_pointer() == 0U &&
          indirect_retry_reads == 2U,
          "failed indirect guest fetch retains RPTR on the unexecuted IB packet");
    check(ring_indirect_retry_gpu.process_ring_buffer(
              read_ring_indirect_retry, write_ring_indirect_retry) &&
          ring_indirect_retry_gpu.ring_buffer_read_pointer() == 3U &&
          indirect_retry_reads == 4U,
          "ring resumes indirect fetch after transient memory fault");

    check(indirect_after_second.reserved_bytes <=
              indirect_before.reserved_bytes + 4U * 1024U * 1024U,
          "keeps aggregate retained indirect staging within its 4 MiB budget");
    struct ConstantDmaMemory {
        std::array<std::uint32_t, 4> words{
            0x3F800000U, 0x40000000U, 0x40400000U, 0x40800000U};
        std::uint32_t reads{0U};
    } constant_dma_memory{};
    const auto read_constant_dma = [](void* context, std::uint32_t address,
                                      std::uint32_t& value) noexcept {
        auto* memory = static_cast<ConstantDmaMemory*>(context);
        if ((address & 3U) != 0U || address < 0x1000U ||
            address >= 0x1010U) return false;
        value = memory->words[(address - 0x1000U) / 4U];
        ++memory->reads;
        return true;
    };
    processor.set_physical_read(read_constant_dma, &constant_dma_memory);
    const std::array<std::uint32_t, 4> load_alu_constants{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_load_alu_constant_opcode << 8U),
        0x1000U, 0U, 4U};
    const auto constant_dma_before = processor.memory_usage();
    check(processor.execute_stream(load_alu_constants) &&
          constant_dma_memory.reads == 4U &&
          processor.register_value(0x4000U) == 0x3F800000U &&
          processor.register_value(0x4001U) == 0x40000000U &&
          processor.register_value(0x4002U) == 0x40400000U &&
          processor.register_value(0x4003U) == 0x40800000U,
          "PM4_LOAD_ALU_CONSTANT DMA copies guest float4 into Xenos ALU bank");
    const auto constant_dma_after_first = processor.memory_usage();
    check(constant_dma_after_first.reserved_bytes >=
              constant_dma_before.reserved_bytes + 4U * sizeof(std::uint32_t),
          "accounts for reusable ALU constant DMA staging capacity");
    check(processor.execute_stream(load_alu_constants),
          "repeats PM4_LOAD_ALU_CONSTANT using retained staging storage");
    const auto constant_dma_after_second = processor.memory_usage();
    check(constant_dma_after_second.reserved_bytes ==
              constant_dma_after_first.reserved_bytes,
          "reuses ALU constant DMA capacity without another allocation");
    constant_dma_memory.reads = 0U;
    const std::array<std::uint32_t, 4> failed_load_alu_constants{
        load_alu_constants[0], 0x100CU, 0U, 2U};
    const auto before_failed_dma = processor.register_value(0x4003U);
    check(!processor.execute_stream(failed_load_alu_constants) &&
          constant_dma_memory.reads == 1U &&
          processor.register_value(0x4003U) == before_failed_dma,
          "failed PM4_LOAD_ALU_CONSTANT DMA does not partially commit registers");
    // Native PM4 writes must be reflected in the shader-visible ALU/BOOL
    // constant banks and retained by GPU snapshots.
    const std::array<std::uint32_t, 4> alu_constant_words{
        std::bit_cast<std::uint32_t>(1.25F),
        std::bit_cast<std::uint32_t>(-2.5F),
        std::bit_cast<std::uint32_t>(3.75F),
        std::bit_cast<std::uint32_t>(4.0F)};
    Pm4PacketView alu_constant_write{
        Pm4PacketType::Type0, 0, 0x4000U, false,
        alu_constant_words, alu_constant_words.size() + 1U};
    check(processor.execute_type0(alu_constant_write),
          "writes native ALU float4 constant registers");
    const auto alu_constant_snapshot = processor.capture_snapshot();
    check(alu_constant_snapshot.alu_constant_written[0] &&
          alu_constant_snapshot.alu_constant_written[1] &&
          alu_constant_snapshot.alu_constant_written[2] &&
          alu_constant_snapshot.alu_constant_written[3],
          "tracks all components of a written ALU constant");
    const std::array<std::uint32_t, 1> bool_constant_word{0x80000005U};
    Pm4PacketView bool_constant_write{
        Pm4PacketType::Type0, 0, 0x4900U, false,
        bool_constant_word, 2U};
    check(processor.execute_type0(bool_constant_write),
          "writes packed native BOOL constant register");
    const auto bool_constant_snapshot = processor.capture_snapshot();
    check(bool_constant_snapshot.bool_constant_written[0] &&
          bool_constant_snapshot.registers[0x4900U] == 0x80000005U,
          "tracks packed BOOL constants for vertex shader synchronization");
    const std::array<std::uint32_t, 2> wait_for_idle_stream{
        (3U << 30U) | (XenosCommandProcessor::native_pm4_wait_for_idle_opcode << 8U),
        0x00000000U
    };
    check(processor.execute_stream(wait_for_idle_stream),
          "executes native PM4 WAIT_FOR_IDLE after synchronous prior commands");
    const std::array<std::uint32_t, 3> malformed_wait_for_idle_stream{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_for_idle_opcode << 8U),
        0x00000000U, 0x00000000U
    };
    check(!processor.execute_stream(malformed_wait_for_idle_stream),
          "rejects WAIT_FOR_IDLE packets with an invalid payload length");
    check(XenosCommandProcessor::decode_one(stream, cursor, packet) == Pm4DecodeResult::Ok &&
          packet.type == Pm4PacketType::Type0 && packet.register_index == 0x123U &&
          packet.payload.size() == 2 && packet.payload[0] == 0xAABBCCDDU,
          "decodes Type-0 register write packet");
    check(processor.execute_type0(packet) &&
          processor.register_value(0x123U) == 0xAABBCCDDU &&
          processor.register_value(0x124U) == 0x01020304U,
          "executes Type-0 consecutive register writes");
    Pm4PacketView predicated_type0 = packet;
    predicated_type0.predicate = true;
    const auto previous_register = processor.register_value(0x123U);
    check(!processor.execute_type0(predicated_type0) &&
          processor.register_value(0x123U) == previous_register,
          "rejects direct predicated Type-0 writes without predicate state");
    Pm4PacketView inconsistent_length = packet;
    inconsistent_length.dword_count = packet.payload.size();
    check(!processor.execute_packet(inconsistent_length) &&
          processor.register_value(0x123U) == previous_register,
          "rejects PM4 views whose declared dword length disagrees with payload");
    Pm4PacketView malformed_type2_view{Pm4PacketType::Type2, 0, 0, false, {}, 2};
    check(!processor.execute_packet(malformed_type2_view),
          "rejects Type-2 views with a noncanonical packet length");

    const std::array<std::uint32_t, 3> repeated_register_stream{
        (0U << 30U) | (1U << 16U) | 0x8000U | 0x234U,
        0x11111111U, 0x22222222U
    };
    cursor = 0;
    check(XenosCommandProcessor::decode_one(repeated_register_stream, cursor, packet) ==
              Pm4DecodeResult::Ok && packet.one_register_write &&
          processor.execute_type0(packet) &&
          processor.register_value(0x234U) == 0x22222222U &&
          processor.register_value(0x235U) == 0U,
          "Type-0 ONE_REG_WR repeats writes to the same register");
    Pm4PacketView overflow{};
    overflow.type = Pm4PacketType::Type0;
    overflow.register_index = 0x7FFFU;
    overflow.payload = std::span<const std::uint32_t>(stream.data(), 2);
    check(!processor.execute_type0(overflow) &&
          processor.register_value(0x7FFFU) == 0U,
          "rejects Type-0 register range overflow without partial writes");

    const std::array<std::uint32_t, 2> last_register_repeat{
        (0U << 30U) | 0x8000U | 0x7FFFU, 0x12345678U
    };
    cursor = 0;
    check(XenosCommandProcessor::decode_one(last_register_repeat, cursor, packet) ==
              Pm4DecodeResult::Ok && packet.one_register_write &&
          processor.execute_type0(packet) &&
          processor.register_value(0x7FFFU) == 0x12345678U,
          "ONE_REG_WR permits multiple writes to the final valid register");

    auto stream_registers_storage = std::make_unique<XenosCommandProcessor>();

    auto& stream_registers = *stream_registers_storage;
    check(stream_registers.execute_stream(last_register_repeat) &&
          stream_registers.register_value(0x7FFFU) == 0x12345678U,
          "PM4 stream executes ONE_REG_WR at the final valid register");
    cursor = 3;
    check(XenosCommandProcessor::decode_one(stream, cursor, packet) == Pm4DecodeResult::Ok &&
          packet.type == Pm4PacketType::Type2 && packet.dword_count == 1,
          "decodes Type-2 padding packet");

    const std::array<std::uint32_t, 2> malformed_type3{0xC0000102U, 0x12345678U};
    cursor = 0;
    check(XenosCommandProcessor::decode_one(malformed_type3, cursor, packet) ==
              Pm4DecodeResult::UnsupportedPacketType && cursor == 0,
          "rejects Type-3 reserved header bits without consuming packet");

    const std::array<std::uint32_t, 1> malformed_type2{0x80000001U};
    cursor = 0;
    check(XenosCommandProcessor::decode_one(malformed_type2, cursor, packet) ==
              Pm4DecodeResult::UnsupportedPacketType && cursor == 0,
          "rejects Type-2 packet with reserved header bits set");
    cursor = 4;
    check(XenosCommandProcessor::decode_one(stream, cursor, packet) == Pm4DecodeResult::Ok &&
          packet.type == Pm4PacketType::Type3 && packet.opcode == 0x4AU &&
          packet.predicate && packet.payload.size() == 2,
          "decodes Type-3 packet and predicate bit");
    check(XenosCommandProcessor::decode_one(stream, cursor, packet) ==
          Pm4DecodeResult::TruncatedPacket,
          "rejects truncated native Type-1 packet without consuming it");
    check(cursor == 7, "cursor remains at unsupported packet");

    const std::array<std::uint32_t, 2> truncated{
        (3U << 30U) | (3U << 16U) | (0x10U << 8U), 0x12345678U
    };
    cursor = 0;
    check(XenosCommandProcessor::decode_one(truncated, cursor, packet) ==
          Pm4DecodeResult::TruncatedPacket && cursor == 0,
          "rejects truncated PM4 packet without advancing cursor");
    const std::array<std::uint32_t, 1> empty_payload{
        (0U << 30U) | (0x20U << 16U)
    };
    cursor = 0;
    check(XenosCommandProcessor::decode_one(empty_payload, cursor, packet) ==
          Pm4DecodeResult::TruncatedPacket,
          "rejects truncated Type-0 payload");
    cursor = 1;
    check(XenosCommandProcessor::decode_one(empty_payload, cursor, packet) ==
          Pm4DecodeResult::EndOfStream,
          "reports end of command stream");

    // Onix360-only software draw packet: 3 XY pairs (float bit patterns) + RGBA.
    auto draw_storage = std::make_unique<XenosCommandProcessor>();
    auto& draw = *draw_storage;
    check(draw.configure_framebuffer(32, 32), "configures command processor framebuffer");
    const std::array<std::uint32_t, 7> tri{
        std::bit_cast<std::uint32_t>(4.0F), std::bit_cast<std::uint32_t>(4.0F),
        std::bit_cast<std::uint32_t>(24.0F), std::bit_cast<std::uint32_t>(4.0F),
        std::bit_cast<std::uint32_t>(4.0F), std::bit_cast<std::uint32_t>(24.0F),
        0xFF55AA33U};
    Pm4PacketView draw_packet{Pm4PacketType::Type3,
        XenosCommandProcessor::onix360_draw_triangle_opcode, 0, false, tri, 8};
    check(draw.execute_packet(draw_packet), "executes Onix360 software triangle packet");
    check(draw.framebuffer().pixels()[10U * 32U + 10U] == 0xFF55AA33U,
          "PM4 software triangle reaches framebuffer");
    draw_packet.payload = std::span<const std::uint32_t>(tri.data(), 6);
    check(!draw.execute_packet(draw_packet), "rejects malformed software draw packet");
    auto texture_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& texture_gpu = *texture_gpu_storage;
    check(texture_gpu.configure_framebuffer(8, 8), "configures texture command framebuffer");
    const std::array<std::uint32_t, 10> texture_command{
        2U, 2U, 1U, 1U, 4U, 4U,
        0xFF000001U, 0xFF000002U, 0xFF000003U, 0xFF000004U};
    Pm4PacketView texture_packet{Pm4PacketType::Type3,
        XenosCommandProcessor::onix360_texture_blit_opcode, 0, false,
        texture_command, texture_command.size() + 1U};
    check(texture_gpu.execute_packet(texture_packet),
          "executes bounded software texture blit packet");
    check(texture_gpu.framebuffer().pixels()[1U * 8U + 1U] == 0xFF000001U &&
          texture_gpu.framebuffer().pixels()[4U * 8U + 4U] == 0xFF000004U,
          "texture packet writes scaled texels to framebuffer");
    const std::array<std::uint32_t, 7> invalid_texture{
        3U, 3U, 0U, 0U, 4U, 4U, 0xFFFFFFFFU};
    texture_packet.payload = invalid_texture;
    check(!texture_gpu.execute_packet(texture_packet),
          "rejects texture packet with inconsistent pixel payload");

    // Retail PM4_DRAW_INDX_2: DMA source, 16-bit big-endian guest indices.
    auto indexed_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& indexed_gpu = *indexed_gpu_storage;
    const std::array<std::uint32_t, 2> index_memory{
        0x00010002U, 0x00030000U};
    const auto read_index_memory = [&index_memory](std::uint64_t address,
                                                   std::uint32_t& value) noexcept {
        if ((address & 3U) != 0U || address / 4U >= index_memory.size())
            return false;
        value = index_memory[static_cast<std::size_t>(address / 4U)];
        return true;
    };
    const std::uint32_t indexed_initiator =
        (3U << 16U) | (0U << 11U) | (0U << 6U) | 4U;
    const std::array<std::uint32_t, 4> draw_indx_2{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        indexed_initiator, 0U, 3U};
    check(indexed_gpu.execute_stream(draw_indx_2, read_index_memory),
          "decodes native DRAW_INDX_2 DMA submission");
    check(indexed_gpu.draw_count() == 1U &&
          indexed_gpu.last_draw().indexed &&
          indexed_gpu.last_draw().indices_available &&
          indexed_gpu.last_draw().primitive_type == 4U &&
          indexed_gpu.last_draw().index_count == 3U &&
          indexed_gpu.last_draw().index_byte_length == 12U &&
          indexed_gpu.last_draw().indices ==
              std::vector<std::uint32_t>{1U, 2U, 3U},
          "fetches 16-bit indices and reports DWORD-sized DMA range");

    // Major modes other than the implemented linear mode must fail closed.
    // The rejected packet must not replace the previously committed draw.
    const auto draw_count_before_unsupported_major_mode = indexed_gpu.draw_count();
    const auto retained_indices_before_unsupported_major_mode =
        indexed_gpu.last_draw().indices;
    const std::uint32_t unsupported_major_mode_initiator =
        indexed_initiator | (1U << 8U);
    const std::array<std::uint32_t, 4> unsupported_major_mode_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        unsupported_major_mode_initiator, 0U, 3U};
    check(!indexed_gpu.execute_stream(
              unsupported_major_mode_draw, read_index_memory) &&
          indexed_gpu.draw_count() == draw_count_before_unsupported_major_mode &&
          indexed_gpu.last_draw().indices ==
              retained_indices_before_unsupported_major_mode,
          "rejects unsupported DRAW_INDX major mode without replacing last draw");

    // A valid index DMA paired with an unimplemented primitive topology must
    // fail closed and preserve the last fully assembled submission.
    const auto draw_count_before_unsupported_primitive =
        indexed_gpu.draw_count();
    const auto retained_indices_before_unsupported_primitive =
        indexed_gpu.last_draw().indices;
    const std::uint32_t unsupported_primitive_initiator =
        (indexed_initiator & ~0x3FU) | 0x07U;
    const std::array<std::uint32_t, 4> unsupported_primitive_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        unsupported_primitive_initiator, 0U, 3U};
    check(!indexed_gpu.execute_stream(
              unsupported_primitive_draw, read_index_memory) &&
          indexed_gpu.draw_count() == draw_count_before_unsupported_primitive &&
          indexed_gpu.last_draw().indices ==
              retained_indices_before_unsupported_primitive,
          "rejects unsupported primitive topology without replacing last draw");

    // Xenos primitive type 0x08 is RECTANGLE_LIST (three guest indices
    // per rectangle), not adjacency. Until the dedicated vertex-shader
    // expansion path exists, reject it and preserve the previous draw.
    const auto draw_count_before_rectangle_list = indexed_gpu.draw_count();
    const auto retained_indices_before_rectangle_list =
        indexed_gpu.last_draw().indices;
    const std::uint32_t rectangle_list_initiator =
        (indexed_initiator & ~0x3FU) | 0x08U;
    const std::array<std::uint32_t, 4> rectangle_list_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        rectangle_list_initiator, 0U, 3U};
    check(!indexed_gpu.execute_stream(
              rectangle_list_draw, read_index_memory) &&
          indexed_gpu.draw_count() == draw_count_before_rectangle_list &&
          indexed_gpu.last_draw().indices ==
              retained_indices_before_rectangle_list,
          "rejects unimplemented Xenos rectangle-list expansion transactionally");

    // Primitive type 0x09 is unused/reserved and must not be accepted as
    // adjacency or as any other drawable topology.
    const auto draw_count_before_reserved_primitive = indexed_gpu.draw_count();
    const auto retained_indices_before_reserved_primitive =
        indexed_gpu.last_draw().indices;
    const std::uint32_t reserved_primitive_initiator =
        (indexed_initiator & ~0x3FU) | 0x09U;
    const std::array<std::uint32_t, 4> reserved_primitive_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        reserved_primitive_initiator, 0U, 3U};
    check(!indexed_gpu.execute_stream(
              reserved_primitive_draw, read_index_memory) &&
          indexed_gpu.draw_count() == draw_count_before_reserved_primitive &&
          indexed_gpu.last_draw().indices ==
              retained_indices_before_reserved_primitive,
          "rejects reserved Xenos primitive type 0x09 transactionally");

    // A 32-bit index stream still reports the complete DWORD range, not
    // merely the number of index elements multiplied by a guessed stride.
    const std::uint32_t indexed_32_initiator =
        (2U << 16U) | (1U << 11U) | 1U;
    const std::array<std::uint32_t, 4> draw_indx_32{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        indexed_32_initiator, 0U, 2U};
    check(indexed_gpu.execute_stream(draw_indx_32, read_index_memory) &&
          indexed_gpu.last_draw().indices_available &&
          indexed_gpu.last_draw().index_byte_length == 8U &&
          indexed_gpu.last_draw().indices ==
              std::vector<std::uint32_t>{0x00010002U, 0x00030000U},
          "fetches 32-bit indices with DWORD-accurate DMA byte length");

    // DRAW_INDX has a leading visualization-query token before the initiator.
    const std::array<std::uint32_t, 5> draw_indx{
        (3U << 30U) | (3U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_opcode << 8U),
        0U, indexed_initiator, 0U, 3U};
    check(indexed_gpu.execute_stream(draw_indx, read_index_memory) &&
          indexed_gpu.draw_count() == 3U &&
          indexed_gpu.last_draw().indices ==
              std::vector<std::uint32_t>{1U, 2U, 3U},
          "decodes DRAW_INDX visualization token and indexed payload");

    // The command processor alternates the active and staging submissions.
    // After the first repeated-size warm-up, another identical draw must not
    // increase the combined retained vector capacity.
    check(indexed_gpu.execute_stream(draw_indx, read_index_memory),
          "reuses DRAW_INDX staging submission on repeated draw");
    const auto warmed_draw_usage = indexed_gpu.memory_usage();
    check(indexed_gpu.execute_stream(draw_indx, read_index_memory) &&
          indexed_gpu.memory_usage().reserved_bytes ==
              warmed_draw_usage.reserved_bytes &&
          indexed_gpu.last_draw().indices ==
              std::vector<std::uint32_t>{1U, 2U, 3U},
          "repeated DRAW_INDX retains staging capacity and index semantics");

    const auto& retained_draw = indexed_gpu.last_draw();
    const auto retained_draw_capacity_bytes =
        (retained_draw.indices.capacity() +
         retained_draw.triangle_indices.capacity() +
         retained_draw.line_indices.capacity() +
         retained_draw.point_indices.capacity() +
         retained_draw.adjacency_indices.capacity()) * sizeof(std::uint32_t);
    check(indexed_gpu.memory_usage().reserved_bytes >=
              retained_draw_capacity_bytes,
          "GPU memory accounting includes retained active draw buffers");

    const auto indexed_snapshot_draw_count = indexed_gpu.draw_count();
    auto indexed_snapshot = indexed_gpu.capture_snapshot();
    auto indexed_restored_storage = std::make_unique<XenosCommandProcessor>();
    auto& indexed_restored = *indexed_restored_storage;
    check(indexed_restored.restore_snapshot(indexed_snapshot) &&
          indexed_restored.draw_count() == indexed_snapshot_draw_count &&
          indexed_restored.last_draw().indices ==
              std::vector<std::uint32_t>{1U, 2U, 3U},
          "preserves decoded indexed draw state in GPU snapshots");
    indexed_snapshot.last_draw.indices.push_back(4U);
    indexed_snapshot.registers[0x123U] = 0xDEADBEEFU;
    const auto indexed_state_before_rejected_restore =
        indexed_restored.capture_snapshot();
    check(!indexed_restored.restore_snapshot(indexed_snapshot) &&
          indexed_restored.draw_count() ==
              indexed_state_before_rejected_restore.draw_count &&
          indexed_restored.last_draw().indices ==
              indexed_state_before_rejected_restore.last_draw.indices &&
          indexed_restored.register_value(0x123U) ==
              indexed_state_before_rejected_restore.registers[0x123U],
          "rejects inconsistent indexed draw snapshot without changing live GPU registers or draw state");

    const std::array<std::uint32_t, 4> malformed_index_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        indexed_initiator, 0U, 1U};
    const auto draw_count_before_bad_packet = indexed_gpu.draw_count();
    check(!indexed_gpu.execute_stream(malformed_index_draw,
                                      read_index_memory) &&
          indexed_gpu.draw_count() == draw_count_before_bad_packet,
          "rejects indexed draw whose DMA range cannot hold requested indices");

    // A late index-DMA read fault must not publish the partially staged draw
    // or replace the last complete submission.
    const auto last_complete_indices = indexed_gpu.last_draw().indices;
    const auto last_complete_draw_count = indexed_gpu.draw_count();
    std::uint32_t partial_index_read_count = 0U;
    const auto fail_second_index_read = [&partial_index_read_count](
        std::uint64_t address, std::uint32_t& value) noexcept {
        ++partial_index_read_count;
        if (address != 0U || partial_index_read_count != 1U)
            return false;
        value = 0x00010002U;
        return true;
    };
    const std::array<std::uint32_t, 4> late_fault_index_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        indexed_32_initiator, 0U, 2U};
    check(!indexed_gpu.execute_stream(
              late_fault_index_draw, fail_second_index_read) &&
          partial_index_read_count == 2U &&
          indexed_gpu.draw_count() == last_complete_draw_count &&
          indexed_gpu.last_draw().indices == last_complete_indices,
          "late index DMA fault preserves the previous complete draw submission");

    // A DMA span may not wrap the 32-bit guest physical address space.
    // The callback must not be invoked for an invalid range.
    std::uint32_t wrapped_dma_reads = 0U;
    const auto wrapped_dma_reader = [&wrapped_dma_reads](
        std::uint64_t, std::uint32_t&) noexcept {
        ++wrapped_dma_reads;
        return true;
    };
    const std::array<std::uint32_t, 4> wrapped_dma_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        (1U << 16U) | (1U << 11U) | 1U,
        0xFFFFFFFCU, 2U};
    const auto draw_count_before_wrapped_dma = indexed_gpu.draw_count();
    check(!indexed_gpu.execute_stream(wrapped_dma_draw, wrapped_dma_reader) &&
          wrapped_dma_reads == 0U &&
          indexed_gpu.draw_count() == draw_count_before_wrapped_dma,
          "rejects guest index DMA address-space wrap before memory access");

    // Invalid guest indices are rejected before vertex fetch/rasterization.
    auto preflight_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& preflight_gpu = *preflight_gpu_storage;
    XenosVertexPipeline::Layout preflight_layout{};
    preflight_layout.element_count = 1U;
    preflight_layout.position_element = 0U;
    preflight_layout.elements[0] = VertexElement{
        0U, 0U, VertexElementFormat::Float32x4};
    preflight_layout.streams[0] = VertexStream{0x1000U, 16U, 2U, 0U};
    check(preflight_gpu.configure_framebuffer(8U, 8U) &&
          preflight_gpu.configure_vertex_layout(preflight_layout),
          "configures bounded vertex stream for indexed draw preflight");
    std::uint32_t vertex_reads = 0U;
    const auto count_vertex_reads = [](void* context, std::uint32_t,
                                       std::uint32_t& value) noexcept {
        auto* count = static_cast<std::uint32_t*>(context);
        ++*count;
        value = 0U;
        return true;
    };
    preflight_gpu.set_physical_read(count_vertex_reads, &vertex_reads);
    const std::array<std::uint32_t, 2> invalid_vertex_indices{
        0x00000001U, 0x00020000U};
    const auto read_invalid_vertex_indices = [&invalid_vertex_indices](
        std::uint64_t address, std::uint32_t& value) noexcept {
        if ((address & 3U) != 0U || address / 4U >= invalid_vertex_indices.size())
            return false;
        value = invalid_vertex_indices[static_cast<std::size_t>(address / 4U)];
        return true;
    };
    const std::uint32_t preflight_initiator =
        (3U << 16U) | (0U << 11U) | (0U << 6U) | 4U;
    const std::array<std::uint32_t, 4> invalid_vertex_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        preflight_initiator, 0U, 2U};
    const auto preflight_draw_count = preflight_gpu.draw_count();
    check(!preflight_gpu.execute_stream(invalid_vertex_draw,
                                        read_invalid_vertex_indices) &&
          vertex_reads == 0U &&
          preflight_gpu.draw_count() == preflight_draw_count,
          "rejects out-of-range indexed vertices before guest fetch or rasterization");

    // Native VFETCH is now resolved from the PM4 fetch-constant register
    // bank when an indexed draw arrives; no host-authored vertex layout is set.
    auto automatic_fetch_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& automatic_fetch_gpu = *automatic_fetch_gpu_storage;
    check(automatic_fetch_gpu.configure_framebuffer(640U, 480U),
          "configures framebuffer for automatic native vertex fetch");
    const std::array<XenosShaderProgram::Instruction,1> identity_vertex_shader{{
        XenosShaderProgram::Instruction{}
    }};
    const std::array<XenosShaderProgram::FlowInstruction,1> invalid_old_flow{{
        XenosShaderProgram::FlowInstruction{
            XenosShaderProgram::FlowOpcode::Jump, 999U}
    }};
    const std::array<XenosShaderProgram::Instruction,1> placeholder_alu{{
        XenosShaderProgram::Instruction{}
    }};
    check(automatic_fetch_gpu.set_vertex_control_flow_program(
              invalid_old_flow, placeholder_alu, XenosShaderProgram::State{}),
          "installs prior control-flow vertex program before shader replacement");
    check(automatic_fetch_gpu.set_vertex_program(identity_vertex_shader,
              XenosShaderProgram::State{}),
          "replaces control-flow program with pass-through vertex shader");
    check(automatic_fetch_gpu.set_vertex_control_flow_program(
              invalid_old_flow, placeholder_alu, XenosShaderProgram::State{}),
          "replaces linear vertex program with control-flow program");
    check(automatic_fetch_gpu.set_vertex_program(identity_vertex_shader,
              XenosShaderProgram::State{}),
          "replaces control-flow program a second time without stale flow state");
    const std::array<std::uint32_t,3> native_vertex_fetch{
        (1U << 19U), (57U << 16U), 3U
    };
    const auto fetch_memory_before = automatic_fetch_gpu.memory_usage();
    check(automatic_fetch_gpu.load_native_fetch_program(native_vertex_fetch),
          "decodes native Xenos VFETCH instruction");
    const auto fetch_memory_after = automatic_fetch_gpu.memory_usage();
    check(automatic_fetch_gpu.native_fetch_program().size() == 1U &&
          fetch_memory_after.used_bytes == fetch_memory_before.used_bytes +
              sizeof(XenosDecodedFetch),
          "retains the installed fetch program but clears decoded fetch scratch");
    const std::array<std::uint32_t,2> vertex_fetch_constant{
        (0x400U << 2U) | 3U, (9U << 2U)
    };
    Pm4PacketView fetch_constant_write{};
    fetch_constant_write.type=Pm4PacketType::Type0;
    fetch_constant_write.register_index=0x4800U;
    fetch_constant_write.payload=vertex_fetch_constant;
    fetch_constant_write.dword_count=3U;
    check(automatic_fetch_gpu.execute_packet(fetch_constant_write),
          "writes native vertex fetch constant through PM4 registers");
    std::size_t automatic_vertex_read_count = 0U;
    const auto read_vertex_buffer=[](void* context,std::uint32_t address,
                                     std::uint32_t& value) noexcept {
        static constexpr std::array<std::uint32_t,9> vertices{
            0xBF4CCCCDU,0xBF4CCCCDU,0x3F000000U,
             0x3F4CCCCDU,0xBF4CCCCDU,0x3F000000U,
             0x00000000U,0x3F4CCCCDU,0x3F000000U
        };
        if(address<0x1000U || address>=0x1024U || (address&3U)!=0U)
            return false;
        ++*static_cast<std::size_t*>(context);
        value=vertices[(address-0x1000U)/4U];
        return true;
    };
    automatic_fetch_gpu.set_physical_read(read_vertex_buffer,
                                          &automatic_vertex_read_count);
    const std::array<std::uint32_t,4> automatic_draw{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_draw_indx_2_opcode << 8U),
        (3U << 16U) | (2U << 6U) | 4U, 0U, 0U
    };
    const auto automatic_read_indices=[](std::uint64_t,
                                         std::uint32_t&) noexcept { return false; };
    // A descriptor one DWORD too short must reject the draw before reading
    // guest vertices or incrementing the submitted-draw counter.
    const std::array<std::uint32_t,2> undersized_vertex_fetch_constant{
        (0x400U << 2U) | 3U, (8U << 2U)
    };
    fetch_constant_write.payload=undersized_vertex_fetch_constant;
    check(automatic_fetch_gpu.execute_packet(fetch_constant_write),
          "updates native vertex fetch constant to undersized buffer");
    check(!automatic_fetch_gpu.execute_stream_with_memory(
              automatic_draw,automatic_read_indices) &&
          automatic_vertex_read_count==0U &&
          automatic_fetch_gpu.draw_count()==0U,
          "rejects undersized native vertex buffer before reads and draw commit");
    fetch_constant_write.payload=vertex_fetch_constant;
    check(automatic_fetch_gpu.execute_packet(fetch_constant_write),
          "restores valid native vertex fetch constant");
    check(automatic_fetch_gpu.execute_stream_with_memory(
              automatic_draw,automatic_read_indices) &&
          automatic_fetch_gpu.draw_count()==1U &&
          automatic_vertex_read_count==9U,
          "native indexed draw fetches all three vertices through VFETCH descriptors");
    const auto automatic_pixels=automatic_fetch_gpu.framebuffer().pixels();
    check(std::any_of(automatic_pixels.begin(),automatic_pixels.end(),
              [](std::uint32_t pixel){return pixel!=0U;}),
          "native VFETCH indexed draw reaches software framebuffer rasterization");

    const auto first_automatic_draw_usage = automatic_fetch_gpu.memory_usage();
    check(automatic_fetch_gpu.execute_stream_with_memory(
              automatic_draw,automatic_read_indices) &&
          automatic_vertex_read_count==18U &&
          automatic_fetch_gpu.memory_usage().reserved_bytes ==
              first_automatic_draw_usage.reserved_bytes,
          "repeated native VFETCH draw reuses fetch-layout staging capacity");
    const auto repeated_automatic_pixels=automatic_fetch_gpu.framebuffer().pixels();
    check(std::any_of(repeated_automatic_pixels.begin(),
              repeated_automatic_pixels.end(),
              [](std::uint32_t pixel){return pixel!=0U;}),
          "rasterization remains active after prepared-vertex lookup reuse");

    // Exercise the command-processor render transaction through a real
    // indexed PM4 submission. An invalid fragment control-flow target makes
    // shading fail; no partially rasterized pixels may escape the scratch
    // framebuffer into the active render target.
    const auto framebuffer_before_fragment_fault =
        automatic_fetch_gpu.framebuffer().pixels();
    const auto front_buffer_before_fragment_fault =
        automatic_fetch_gpu.framebuffer().front_buffer();
    const auto presents_before_fragment_fault =
        automatic_fetch_gpu.framebuffer().present_count();
    const auto draws_before_fragment_fault = automatic_fetch_gpu.draw_count();
    check(std::any_of(framebuffer_before_fragment_fault.begin(),
              framebuffer_before_fragment_fault.end(),
              [](std::uint32_t pixel){return pixel!=0U;}),
          "fragment rollback starts from a framebuffer containing prior draw output");
    const std::array<XenosShaderProgram::FlowInstruction,1>
        failing_fragment_flow{{
            XenosShaderProgram::FlowInstruction{
                XenosShaderProgram::FlowOpcode::Jump, 999U}
        }};
    const std::array<XenosShaderProgram::Instruction,1>
        failing_fragment_alu{{XenosShaderProgram::Instruction{}}};
    check(automatic_fetch_gpu.set_fragment_control_flow_program(
              failing_fragment_flow, failing_fragment_alu,
              XenosShaderProgram::State{}),
          "installs deliberately invalid fragment flow for rollback regression");
    check(!automatic_fetch_gpu.execute_stream_with_memory(
              automatic_draw, automatic_read_indices) &&
          automatic_fetch_gpu.framebuffer().pixels() ==
              framebuffer_before_fragment_fault &&
          automatic_fetch_gpu.framebuffer().front_buffer() ==
              front_buffer_before_fragment_fault &&
          automatic_fetch_gpu.framebuffer().present_count() ==
              presents_before_fragment_fault &&
          automatic_fetch_gpu.draw_count() == draws_before_fragment_fault + 1U,
          "PM4 draw reaches fragment execution, counts the submitted draw, and preserves live and presented framebuffer state on shader failure");
    automatic_fetch_gpu.clear_fragment_program();

    auto stream_gpu_storage = std::make_unique<XenosCommandProcessor>();

    auto& stream_gpu = *stream_gpu_storage;
    check(stream_gpu.configure_framebuffer(8, 8), "configures stream framebuffer");
    const std::array<std::uint32_t, 4> clear_present{
        (3U << 30U) | (0xF1U << 8U), 0xFF123456U,
        (3U << 30U) | (0xF2U << 8U), 0U
    };
    check(stream_gpu.execute_stream(clear_present), "executes clear and present stream");
    check(stream_gpu.framebuffer().pixels()[0] == 0xFF123456U &&
          stream_gpu.framebuffer().front_buffer()[0] == 0xFF123456U &&
          stream_gpu.framebuffer().present_count() == 1U,
          "clear and present update front buffer");
    const Pm4PacketView predicated_clear{
        Pm4PacketType::Type3, XenosCommandProcessor::onix360_clear_opcode,
        0, true, std::span<const std::uint32_t>(clear_present.data() + 1, 1), 2};
    check(!stream_gpu.execute_packet(predicated_clear) &&
          stream_gpu.framebuffer().pixels()[0] == 0xFF123456U,
          "rejects predicated packet until GPU predicate state is implemented");
    const std::array<std::uint32_t, 2> predicated_stream{
        (3U << 30U) | (1U << 16U) | (0xF1U << 8U) | 1U,
        0xFFABCDEFU
    };
    check(!stream_gpu.execute_stream(predicated_stream) &&
          stream_gpu.framebuffer().pixels()[0] == 0xFF123456U,
          "decoded predicated stream is rejected without changing framebuffer");
    const std::array<std::uint32_t, 3> native_nop_stream{
        (3U << 30U) | (1U << 16U) | (0x10U << 8U),
        0xDEADBEEFU, 0xCAFEBABEU
    };
    const auto old_present_count = stream_gpu.framebuffer().present_count();
    check(stream_gpu.execute_stream(native_nop_stream),
          "executes native PM4 NOP packet as a side-effect-free command");
    check(stream_gpu.framebuffer().present_count() == old_present_count &&
          stream_gpu.framebuffer().pixels()[0] == 0xFF123456U,
          "native PM4 NOP leaves framebuffer state unchanged");
    const std::array<std::uint32_t, 2> unknown_stream{
        (3U << 30U) | (0xE1U << 8U), 0U
    };
    check(!stream_gpu.execute_stream(unknown_stream), "rejects unknown PM4 command");

    const auto gpu_snapshot = stream_gpu.capture_snapshot();
    auto restored_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& restored_gpu = *restored_gpu_storage;
    check(restored_gpu.restore_snapshot(gpu_snapshot),
          "restores Xenos registers and framebuffer snapshot");
    check(restored_gpu.framebuffer().pixels() == stream_gpu.framebuffer().pixels() &&
          restored_gpu.framebuffer().front_buffer() ==
              stream_gpu.framebuffer().front_buffer() &&
          restored_gpu.framebuffer().present_count() ==
              stream_gpu.framebuffer().present_count(),
          "GPU save state preserves presented and working framebuffer contents");
    auto malformed_gpu_snapshot = gpu_snapshot;
    malformed_gpu_snapshot.registers.pop_back();
    check(!restored_gpu.restore_snapshot(malformed_gpu_snapshot),
          "rejects malformed GPU register snapshot");

    auto malformed_framebuffer_snapshot = gpu_snapshot;
    malformed_framebuffer_snapshot.framebuffer.width = 1920U;
    check(!restored_gpu.restore_snapshot(malformed_framebuffer_snapshot),
          "rejects framebuffer snapshot with inconsistent pixel storage");

    check(restored_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, 0x8000U) &&
          restored_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          restored_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 2U) &&
          restored_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 5U),
          "sets valid live ring cursors before malformed restore check");
    const auto live_ring_before_reject = restored_gpu.capture_snapshot();
    auto malformed_ring_snapshot = gpu_snapshot;
    malformed_ring_snapshot.registers[
        XenosCommandProcessor::cp_rb_base_index] = 0x9000U;
    malformed_ring_snapshot.registers[
        XenosCommandProcessor::cp_rb_cntl_index] = 1U;
    malformed_ring_snapshot.registers[
        XenosCommandProcessor::cp_rb_rptr_index] = 8U;
    malformed_ring_snapshot.registers[
        XenosCommandProcessor::cp_rb_wptr_index] = 3U;
    check(!restored_gpu.restore_snapshot(malformed_ring_snapshot) &&
          restored_gpu.ring_buffer_base() == 0x8000U &&
          restored_gpu.ring_buffer_read_pointer() == 2U &&
          restored_gpu.ring_buffer_write_pointer() == 5U &&
          restored_gpu.capture_snapshot().registers ==
              live_ring_before_reject.registers,
          "rejects out-of-range restored ring cursor without changing live GPU state");

    // WAIT_REG_MEM memory-space polling must use the same reader supplied
    // to execute_stream, rather than requiring an unrelated callback channel.
    auto wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& wait_gpu = *wait_gpu_storage;
    const std::array<std::uint32_t, 6> wait_equal{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x1000U, 0xA5A55A5AU, 0xFFFFFFFFU, 0U
    };
    std::uint32_t wait_reads = 0U;
    const auto stream_memory_reader = [&wait_reads](std::uint64_t address,
                                                     std::uint32_t& value) noexcept {
        ++wait_reads;
        if (address != 0x1000U) return false;
        value = 0xA5A55A5AU;
        return true;
    };
    check(wait_gpu.execute_stream(wait_equal, stream_memory_reader) &&
          wait_reads == 1U,
          "WAIT_REG_MEM memory poll uses execute_stream reader");
    const std::array<std::uint32_t, 6> wait_mismatch{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x1000U, 0x11223344U, 0xFFFFFFFFU, 0U
    };
    wait_reads = 0U;
    check(!wait_gpu.execute_stream(wait_mismatch, stream_memory_reader) &&
          wait_reads == 1U,
          "WAIT_REG_MEM rejects a comparison that is not yet satisfied");
    wait_gpu.cancel_pending_stream();
    const std::array<std::uint32_t, 6> wait_bad_address{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x2000U, 0xA5A55A5AU, 0xFFFFFFFFU, 0U
    };
    wait_reads = 0U;
    check(!wait_gpu.execute_stream(wait_bad_address, stream_memory_reader) &&
          wait_reads == 1U,
          "WAIT_REG_MEM propagates guest memory read faults");

    // Multiple top-level indirect calls share one preorder staging cache.
    // Each root must consume only the descendants appended by its own preflight.
    auto multi_root_indirect_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& multi_root_indirect_gpu = *multi_root_indirect_gpu_storage;
    constexpr std::uint32_t multi_root_child_a = 0x3000U;
    constexpr std::uint32_t multi_root_child_b = 0x4000U;
    const std::array<std::uint32_t, 6> multi_root_indirect_stream{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        multi_root_child_a, 2U,
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        multi_root_child_b, 2U
    };
    const std::array<std::uint32_t, 2> multi_root_child_words_a{
        (3U << 30U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U),
        0xA11CE001U
    };
    const std::array<std::uint32_t, 2> multi_root_child_words_b{
        (3U << 30U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U),
        0xA11CE002U
    };
    std::size_t multi_root_child_a_reads = 0U;
    std::size_t multi_root_child_b_reads = 0U;
    const auto read_multi_root_indirect =
        [&](std::uint64_t address, std::uint32_t& value) {
            if (address >= multi_root_child_a &&
                address < multi_root_child_a + sizeof(multi_root_child_words_a)) {
                ++multi_root_child_a_reads;
                value = multi_root_child_words_a[
                    (address - multi_root_child_a) / sizeof(std::uint32_t)];
                return true;
            }
            if (address >= multi_root_child_b &&
                address < multi_root_child_b + sizeof(multi_root_child_words_b)) {
                ++multi_root_child_b_reads;
                value = multi_root_child_words_b[
                    (address - multi_root_child_b) / sizeof(std::uint32_t)];
                return true;
            }
            return false;
        };
    check(multi_root_indirect_gpu.execute_stream(
              multi_root_indirect_stream, read_multi_root_indirect) &&
          multi_root_child_a_reads == multi_root_child_words_a.size() &&
          multi_root_child_b_reads == multi_root_child_words_b.size(),
          "separate top-level indirect trees consume their own cached descendants exactly once");

    // Oversized primary command streams must be rejected before decoding.
    std::vector<std::uint32_t> oversized_stream(
        XenosCommandProcessor::maximum_command_stream_dwords + 1U, 0x80000000U);
    auto bounded_stream_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& bounded_stream_gpu = *bounded_stream_gpu_storage;
    check(!bounded_stream_gpu.execute_stream(oversized_stream),
          "rejects primary PM4 stream above the 4 MiB input budget");
    const auto unused_memory_reader = [](std::uint64_t,
                                         std::uint32_t&) { return false; };
    check(!bounded_stream_gpu.execute_stream_with_memory(
              oversized_stream, unused_memory_reader),
          "rejects memory-aware PM4 stream above the 4 MiB input budget");
    check(bounded_stream_gpu.execute_stream(std::span<const std::uint32_t>{}),
          "accepts an empty bounded PM4 stream");

    auto snapshot_source_gpu_storage = std::make_unique<XenosCommandProcessor>();

    auto& snapshot_source_gpu = *snapshot_source_gpu_storage;
    XenosCommandProcessor::Snapshot reusable_gpu_snapshot;
    check(snapshot_source_gpu.capture_snapshot(reusable_gpu_snapshot),
          "captures GPU state into caller-owned snapshot");
    const auto* retained_registers = reusable_gpu_snapshot.registers.data();
    const auto* retained_gpu_pixels = reusable_gpu_snapshot.framebuffer.pixels.data();
    check(snapshot_source_gpu.capture_snapshot(reusable_gpu_snapshot) &&
          reusable_gpu_snapshot.registers.data() == retained_registers &&
          reusable_gpu_snapshot.framebuffer.pixels.data() == retained_gpu_pixels,
          "repeated GPU capture reuses register and framebuffer storage");

    // Every public native shader loader applies the command-processor
    // budget before decoding or allocating intermediate translation vectors.
    auto bounded_shader_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& bounded_shader_gpu = *bounded_shader_gpu_storage;
    const std::vector<std::uint32_t> oversized_shader_storage(
        XenosCommandProcessor::maximum_native_shader_dwords+3U,0U);
    const auto oversized_shader=std::span<const std::uint32_t>(
        oversized_shader_storage);
    const XenosShaderProgram::State empty_shader_state{};
    const std::array<XenosShaderProgram::FlowInstruction,1> one_flow{{
        {XenosShaderProgram::FlowOpcode::End}
    }};
    check(!bounded_shader_gpu.load_native_vertex_alu_program(
              oversized_shader,empty_shader_state),
          "rejects oversized standalone native vertex ALU before translation");
    check(!bounded_shader_gpu.load_native_vertex_shader(
              oversized_shader,oversized_shader,empty_shader_state),
          "rejects oversized split native vertex shader streams before translation");
    check(!bounded_shader_gpu.load_vertex_control_flow_with_native_alu(
              one_flow,oversized_shader,empty_shader_state),
          "rejects oversized ALU input for retained vertex control flow");
    check(!bounded_shader_gpu.load_native_fetch_program(oversized_shader),
          "rejects oversized native fetch stream at the GPU boundary");

    // A rejected native vertex replacement must not disturb the installed
    // control-flow/ALU pair. Compare the full public snapshot around failure.
    auto transactional_shader_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& transactional_shader_gpu = *transactional_shader_gpu_storage;
    check(transactional_shader_gpu.set_vertex_control_flow_program(
              one_flow, placeholder_alu, empty_shader_state),
          "installs baseline vertex control-flow shader for replacement rollback");
    XenosCommandProcessor::Snapshot shader_before_failed_load{};
    XenosCommandProcessor::Snapshot shader_after_failed_load{};
    check(transactional_shader_gpu.capture_snapshot(shader_before_failed_load),
          "captures baseline vertex shader before rejected native replacement");
    check(!transactional_shader_gpu.load_native_vertex_shader(
              std::span<const std::uint32_t>{},
              std::span<const std::uint32_t>{}, empty_shader_state),
          "rejects empty native vertex control-flow and ALU streams");
    check(transactional_shader_gpu.capture_snapshot(shader_after_failed_load) &&
          shader_after_failed_load.vertex_control_flow_enabled ==
              shader_before_failed_load.vertex_control_flow_enabled &&
          shader_after_failed_load.vertex_program_enabled ==
              shader_before_failed_load.vertex_program_enabled &&
          shader_after_failed_load.vertex_flow_program.size() ==
              shader_before_failed_load.vertex_flow_program.size() &&
          shader_after_failed_load.vertex_flow_program[0].opcode ==
              shader_before_failed_load.vertex_flow_program[0].opcode &&
          shader_after_failed_load.vertex_flow_program[0].target ==
              shader_before_failed_load.vertex_flow_program[0].target &&
          shader_after_failed_load.vertex_alu_program.size() ==
              shader_before_failed_load.vertex_alu_program.size() &&
          shader_after_failed_load.vertex_alu_program[0].opcode ==
              shader_before_failed_load.vertex_alu_program[0].opcode,
          "failed native vertex replacement preserves installed flow and ALU snapshot");

    // Ring staging is reused across packets, but a failed guest-memory
    // fetch must discard partial logical contents without releasing capacity.
    auto ring_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& ring_gpu = *ring_gpu_storage;
    constexpr std::uint32_t ring_base = 0x1000U;
    std::array<std::uint32_t, 8> ring_words{};
    ring_words[0] = (3U << 30U) | (1U << 16U) |
                    (XenosCommandProcessor::native_pm4_nop_opcode << 8U);
    ring_words[1] = 0U;
    ring_words[2] = 0U;
    check(ring_gpu.write_register(XenosCommandProcessor::cp_rb_base_index,
                                  ring_base), "configures PM4 ring base");
    check(ring_gpu.write_register(XenosCommandProcessor::cp_rb_cntl_index, 1U),
          "configures minimum PM4 ring size");
    check(ring_gpu.write_register(XenosCommandProcessor::cp_rb_rptr_index, 0U),
          "initializes PM4 ring read pointer");
    check(ring_gpu.write_register(XenosCommandProcessor::cp_rb_wptr_index, 3U),
          "initializes PM4 ring write pointer");
    const auto ring_read = [&](std::uint64_t address, std::uint32_t& value) {
        if (address < ring_base || address >= ring_base + ring_words.size() * 4U)
            return false;
        value = ring_words[(address - ring_base) / 4U];
        return true;
    };
    const auto ring_write = [](std::uint64_t, std::uint32_t) { return true; };
    const auto ring_usage_before_staging = ring_gpu.memory_usage();
    bool fail_ring_payload_once = true;
    const auto flaky_ring_read = [&](std::uint64_t address, std::uint32_t& value) {
        if (fail_ring_payload_once && address == ring_base + 4U) {
            fail_ring_payload_once = false;
            return false;
        }
        return ring_read(address, value);
    };
    check(!ring_gpu.process_ring_buffer(flaky_ring_read, ring_write) &&
          ring_gpu.ring_buffer_read_pointer() == 0U,
          "failed ring staging leaves RPTR on the unexecuted packet");
    const auto failed_ring_usage = ring_gpu.memory_usage();
    check(failed_ring_usage.used_bytes >= 0x8000U * sizeof(std::uint32_t) &&
          failed_ring_usage.reserved_bytes >= failed_ring_usage.used_bytes,
          "failed ring staging retains bounded reusable storage");
    check(ring_gpu.process_ring_buffer(ring_read, ring_write) &&
          ring_gpu.ring_buffer_read_pointer() == 3U,
          "ring packet succeeds after transient guest-memory read failure");
    const auto first_ring_success_usage = ring_gpu.memory_usage();
    check(first_ring_success_usage.used_bytes ==
              ring_usage_before_staging.used_bytes &&
          first_ring_success_usage.reserved_bytes >=
              ring_usage_before_staging.reserved_bytes,
          "successful ring dispatch clears logical staging while retaining capacity");
    check(ring_gpu.write_register(XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          ring_gpu.write_register(XenosCommandProcessor::cp_rb_wptr_index, 3U) &&
          ring_gpu.process_ring_buffer(ring_read, ring_write),
          "repeated ring packet reuses staged command storage");
    const auto repeated_ring_usage = ring_gpu.memory_usage();
    check(repeated_ring_usage.reserved_bytes ==
              first_ring_success_usage.reserved_bytes,
          "repeated same-sized ring packet does not grow retained capacity");

    // A blocked WAIT_REG_MEM is guest-visible ring state: preserve its
    // RPTR/WPTR configuration and pending flag across a GPU checkpoint.
    auto waiting_ring_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& waiting_ring_gpu = *waiting_ring_gpu_storage;
    constexpr std::uint32_t waiting_ring_base = 0x7000U;
    constexpr std::uint32_t waiting_ring_target = 0x7100U;
    std::array<std::uint32_t, 6> waiting_ring_words{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, waiting_ring_target, 0xA5A55A5AU, 0xFFFFFFFFU, 0U};
    std::uint32_t waiting_memory_value = 0x11223344U;
    const auto read_waiting_ring = [&](std::uint64_t address,
                                       std::uint32_t& value) {
        if (address == waiting_ring_target) {
            value = waiting_memory_value;
            return true;
        }
        if (address < waiting_ring_base ||
            address >= waiting_ring_base + waiting_ring_words.size() * 4U ||
            (address & 3U) != 0U)
            return false;
        value = waiting_ring_words[(address - waiting_ring_base) / 4U];
        return true;
    };
    const auto write_waiting_ring = [](std::uint64_t, std::uint32_t) {
        return true;
    };
    check(waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, waiting_ring_base) &&
          waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 6U) &&
          waiting_ring_gpu.process_ring_buffer(
              read_waiting_ring, write_waiting_ring) &&
          waiting_ring_gpu.wait_pending() &&
          waiting_ring_gpu.ring_buffer_read_pointer() == 0U,
          "unmatched ring WAIT_REG_MEM remains pending at its packet");
    const auto waiting_ring_snapshot = waiting_ring_gpu.capture_snapshot();
    check(waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, 0x7200U) &&
          waiting_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 0U) &&
          waiting_ring_gpu.restore_snapshot(waiting_ring_snapshot) &&
          waiting_ring_gpu.wait_pending() &&
          waiting_ring_gpu.ring_buffer_base() == waiting_ring_base &&
          waiting_ring_gpu.ring_buffer_read_pointer() == 0U &&
          waiting_ring_gpu.ring_buffer_write_pointer() == 6U,
          "GPU snapshot restores pending WAIT and ring pointers/configuration");
    waiting_memory_value = 0xA5A55A5AU;
    check(waiting_ring_gpu.process_ring_buffer(
              read_waiting_ring, write_waiting_ring) &&
          !waiting_ring_gpu.wait_pending() &&
          waiting_ring_gpu.ring_buffer_read_pointer() == 6U,
          "restored pending ring WAIT resumes and consumes packet when condition matches");

    // A failed RPTR memory writeback must be retryable without fetching and
    // executing the already-consumed ring packet a second time.
    auto writeback_retry_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& writeback_retry_gpu = *writeback_retry_gpu_storage;
    constexpr std::uint32_t writeback_ring_base = 0x5000U;
    constexpr std::uint32_t writeback_pointer_address = 0x6000U;
    std::array<std::uint32_t, 3> writeback_ring_words{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_nop_opcode << 8U),
        0U, 0U};
    std::size_t writeback_ring_reads = 0U;
    std::size_t writeback_attempts = 0U;
    std::uint32_t published_read_pointer = 0U;
    check(writeback_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, writeback_ring_base) &&
          writeback_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          writeback_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          writeback_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 3U) &&
          writeback_retry_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_addr_index,
              writeback_pointer_address),
          "configures ring RPTR writeback retry regression");
    const auto read_writeback_ring = [&](std::uint64_t address,
                                         std::uint32_t& value) {
        if (address < writeback_ring_base ||
            address >= writeback_ring_base + writeback_ring_words.size() * 4U)
            return false;
        ++writeback_ring_reads;
        value = writeback_ring_words[(address - writeback_ring_base) / 4U];
        return true;
    };
    const auto flaky_writeback = [&](std::uint64_t address,
                                     std::uint32_t value) {
        ++writeback_attempts;
        if (address != writeback_pointer_address) return false;
        if (writeback_attempts == 1U) return false;
        published_read_pointer = value;
        return true;
    };
    check(!writeback_retry_gpu.process_ring_buffer(
              read_writeback_ring, flaky_writeback) &&
          writeback_retry_gpu.ring_buffer_read_pointer() == 3U &&
          writeback_ring_reads == 3U && published_read_pointer == 0U,
          "failed RPTR writeback retains consumed position after one packet execution");
    check(writeback_retry_gpu.process_ring_buffer(
              read_writeback_ring, flaky_writeback) &&
          writeback_retry_gpu.ring_buffer_read_pointer() == 3U &&
          writeback_ring_reads == 3U && published_read_pointer == 3U &&
          writeback_attempts == 2U,
          "RPTR writeback retry publishes pointer without replaying consumed packet");

    // EVENT_WRITE_SHD commits once even if the later ring RPTR publication
    // fails; the next service call must publish RPTR without replaying the event.
    struct EventRingWritebackState {
        std::uint32_t event_value{0U};
        std::uint32_t published_rptr{0U};
        std::size_t event_writes{0U};
        std::size_t rptr_attempts{0U};
        std::size_t ring_reads{0U};
    } event_ring_state;
    auto event_ring_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& event_ring_gpu = *event_ring_gpu_storage;
    constexpr std::uint32_t event_ring_base = 0x6800U;
    constexpr std::uint32_t event_ring_rptr_address = 0x6900U;
    constexpr std::uint32_t event_ring_event_address = 0x6A00U;
    std::array<std::uint32_t, 4> event_ring_words{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, event_ring_event_address, 0xC0DEC0DEU};
    check(event_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, event_ring_base) &&
          event_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          event_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          event_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 4U) &&
          event_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_addr_index,
              event_ring_rptr_address),
          "configures EVENT_WRITE_SHD ring publication regression");
    event_ring_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t value) noexcept {
            auto* state = static_cast<EventRingWritebackState*>(context);
            if (address != event_ring_event_address) return false;
            ++state->event_writes;
            state->event_value = value;
            return true;
        }, &event_ring_state);
    const auto read_event_ring = [&](std::uint64_t address,
                                     std::uint32_t& value) {
        if (address < event_ring_base ||
            address >= event_ring_base + event_ring_words.size() * 4U)
            return false;
        ++event_ring_state.ring_reads;
        value = event_ring_words[(address - event_ring_base) / 4U];
        return true;
    };
    const auto publish_event_ring_rptr = [&](std::uint64_t address,
                                              std::uint32_t value) {
        if (address != event_ring_rptr_address) return false;
        ++event_ring_state.rptr_attempts;
        if (event_ring_state.rptr_attempts == 1U) return false;
        event_ring_state.published_rptr = value;
        return true;
    };
    check(!event_ring_gpu.process_ring_buffer(
              read_event_ring, publish_event_ring_rptr) &&
          event_ring_gpu.ring_buffer_read_pointer() == 4U &&
          event_ring_state.event_value == 0xC0DEC0DEU &&
          event_ring_state.event_writes == 1U &&
          event_ring_state.ring_reads == 4U &&
          event_ring_state.published_rptr == 0U &&
          event_ring_gpu.event_write_completion_count() == 1U,
          "EVENT_WRITE_SHD commits before a failed RPTR publication exactly once");
    check(event_ring_gpu.process_ring_buffer(
              read_event_ring, publish_event_ring_rptr) &&
          event_ring_gpu.ring_buffer_read_pointer() == 4U &&
          event_ring_state.event_writes == 1U &&
          event_ring_state.ring_reads == 4U &&
          event_ring_state.rptr_attempts == 2U &&
          event_ring_state.published_rptr == 4U &&
          event_ring_gpu.event_write_completion_count() == 1U,
          "RPTR retry publishes the completed event without replaying its DMA write");

    // The diagnostic completion sequence must saturate rather than wrap
    // when a valid EVENT_WRITE_SHD arrives at the uint64_t limit.
    auto saturated_event_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& saturated_event_gpu = *saturated_event_gpu_storage;
    std::size_t saturated_event_writes = 0U;
    saturated_event_gpu.set_physical_writeback(
        [](void* context, std::uint32_t, std::uint32_t) noexcept {
            ++*static_cast<std::size_t*>(context);
            return true;
        }, &saturated_event_writes);
    auto saturated_event_snapshot = saturated_event_gpu.capture_snapshot();
    saturated_event_snapshot.event_write_completion_count =
        (std::numeric_limits<std::uint64_t>::max)();
    check(saturated_event_gpu.restore_snapshot(saturated_event_snapshot),
          "restores saturated EVENT_WRITE_SHD diagnostic sequence");
    const std::array<std::uint32_t, 4> saturated_event_packet{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x6B00U, 0x12345678U};
    check(saturated_event_gpu.execute_stream(saturated_event_packet) &&
          saturated_event_writes == 1U &&
          saturated_event_gpu.event_write_completion_count() ==
              (std::numeric_limits<std::uint64_t>::max)(),
          "EVENT_WRITE_SHD completion diagnostic saturates without wrapping");

    // If a later packet in the same ring pass is malformed, earlier
    // committed packets must not be replayed when the guest repairs the tail.
    struct PartialRingState {
        std::uint32_t event_value{0U};
        std::uint32_t published_rptr{0U};
        std::size_t event_writes{0U};
        std::size_t rptr_writes{0U};
        std::size_t ring_reads{0U};
    } partial_ring_state;
    auto partial_ring_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& partial_ring_gpu = *partial_ring_gpu_storage;
    constexpr std::uint32_t partial_ring_base = 0x6C00U;
    constexpr std::uint32_t partial_ring_rptr_address = 0x6D00U;
    constexpr std::uint32_t partial_ring_event_address = 0x6E00U;
    std::array<std::uint32_t, 8> partial_ring_words{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, partial_ring_event_address, 0xFACE1234U,
        (3U << 30U) | (0xE1U << 8U), 0U, 0U, 0U};
    check(partial_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, partial_ring_base) &&
          partial_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 2U) &&
          partial_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          partial_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 6U) &&
          partial_ring_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_addr_index,
              partial_ring_rptr_address),
          "configures ring with a committed event followed by a malformed packet");
    partial_ring_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t value) noexcept {
            auto* state = static_cast<PartialRingState*>(context);
            if (address != partial_ring_event_address) return false;
            ++state->event_writes;
            state->event_value = value;
            return true;
        }, &partial_ring_state);
    const auto read_partial_ring = [&](std::uint64_t address,
                                       std::uint32_t& value) {
        if (address < partial_ring_base ||
            address >= partial_ring_base + partial_ring_words.size() * 4U)
            return false;
        ++partial_ring_state.ring_reads;
        value = partial_ring_words[(address - partial_ring_base) / 4U];
        return true;
    };
    const auto publish_partial_ring_rptr = [&](std::uint64_t address,
                                                std::uint32_t value) {
        if (address != partial_ring_rptr_address) return false;
        ++partial_ring_state.rptr_writes;
        partial_ring_state.published_rptr = value;
        return true;
    };
    check(!partial_ring_gpu.process_ring_buffer(
              read_partial_ring, publish_partial_ring_rptr) &&
          partial_ring_gpu.ring_buffer_read_pointer() == 4U &&
          partial_ring_state.event_writes == 1U &&
          partial_ring_state.event_value == 0xFACE1234U &&
          partial_ring_state.rptr_writes == 0U,
          "malformed ring tail preserves earlier committed packet progress");
    partial_ring_words[4] = (3U << 30U) |
        (XenosCommandProcessor::native_pm4_nop_opcode << 8U);
    check(partial_ring_gpu.process_ring_buffer(
              read_partial_ring, publish_partial_ring_rptr) &&
          partial_ring_gpu.ring_buffer_read_pointer() == 6U &&
          partial_ring_state.event_writes == 1U &&
          partial_ring_state.rptr_writes == 1U &&
          partial_ring_state.published_rptr == 6U,
          "repairing ring tail resumes at saved RPTR without replaying committed event");

    // A ring WAIT_REG_MEM remains at RPTR while its condition is false,
    // then resumes exactly once after guest memory satisfies the comparison.
    auto ring_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& ring_wait_gpu = *ring_wait_gpu_storage;
    constexpr std::uint32_t ring_wait_base = 0x7000U;
    constexpr std::uint32_t ring_wait_poll_address = 0x1000U;
    std::array<std::uint32_t, 6> ring_wait_words{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, ring_wait_poll_address, 0xA5A55A5AU, 0xFFFFFFFFU, 0U};
    std::uint32_t ring_wait_memory_value = 0U;
    std::size_t ring_wait_poll_reads = 0U;
    check(ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, ring_wait_base) &&
          ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 2U) &&
          ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 6U),
          "configures ring WAIT_REG_MEM retry regression");
    const auto ring_wait_reader = [&](std::uint64_t address,
                                      std::uint32_t& value) {
        if (address >= ring_wait_base &&
            address < ring_wait_base + ring_wait_words.size() * 4U) {
            value = ring_wait_words[(address - ring_wait_base) / 4U];
            return true;
        }
        if (address == ring_wait_poll_address) {
            ++ring_wait_poll_reads;
            value = ring_wait_memory_value;
            return true;
        }
        return false;
    };
    const auto ring_wait_writer = [](std::uint64_t, std::uint32_t) {
        return true;
    };
    check(ring_wait_gpu.process_ring_buffer(ring_wait_reader, ring_wait_writer) &&
          ring_wait_gpu.wait_pending() &&
          ring_wait_gpu.ring_buffer_read_pointer() == 0U &&
          ring_wait_poll_reads == 1U,
          "unsatisfied ring WAIT_REG_MEM keeps RPTR on the wait packet");
    ring_wait_memory_value = 0xA5A55A5AU;
    check(ring_wait_gpu.process_ring_buffer(ring_wait_reader, ring_wait_writer) &&
          !ring_wait_gpu.wait_pending() &&
          ring_wait_gpu.ring_buffer_read_pointer() == 6U &&
          ring_wait_poll_reads == 2U,
          "satisfied ring WAIT_REG_MEM resumes and consumes the packet once");

    // A WAIT packet may straddle the physical end of the ring. Its staged
    // payload and retry cursor must preserve the wrapped packet boundary.
    auto wrapped_ring_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& wrapped_ring_wait_gpu = *wrapped_ring_wait_gpu_storage;
    constexpr std::uint32_t wrapped_ring_wait_base = 0x7200U;
    constexpr std::uint32_t wrapped_ring_wait_poll_address = 0x1800U;
    const std::array<std::uint32_t, 8> wrapped_ring_wait_words{
        wrapped_ring_wait_poll_address, 0xA5A55A5AU, 0xFFFFFFFFU, 0U,
        0U, 0U,
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U};
    std::uint32_t wrapped_ring_wait_memory_value = 0U;
    std::size_t wrapped_ring_wait_poll_reads = 0U;
    check(wrapped_ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index,
              wrapped_ring_wait_base) &&
          wrapped_ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 2U) &&
          wrapped_ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 6U) &&
          wrapped_ring_wait_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 4U),
          "configures wrapped ring WAIT_REG_MEM regression");
    const auto read_wrapped_ring_wait =
        [&](std::uint64_t address, std::uint32_t& value) {
            if (address >= wrapped_ring_wait_base &&
                address < wrapped_ring_wait_base + 8U * 4U) {
                value = wrapped_ring_wait_words[
                    (address - wrapped_ring_wait_base) / 4U];
                return true;
            }
            if (address == wrapped_ring_wait_poll_address) {
                ++wrapped_ring_wait_poll_reads;
                value = wrapped_ring_wait_memory_value;
                return true;
            }
            return false;
        };
    check(wrapped_ring_wait_gpu.process_ring_buffer(
              read_wrapped_ring_wait, ring_wait_writer) &&
          wrapped_ring_wait_gpu.wait_pending() &&
          wrapped_ring_wait_gpu.ring_buffer_read_pointer() == 6U &&
          wrapped_ring_wait_poll_reads == 1U,
          "wrapped ring WAIT stays at its header while condition is pending");
    wrapped_ring_wait_memory_value = 0xA5A55A5AU;
    check(wrapped_ring_wait_gpu.process_ring_buffer(
              read_wrapped_ring_wait, ring_wait_writer) &&
          !wrapped_ring_wait_gpu.wait_pending() &&
          wrapped_ring_wait_gpu.ring_buffer_read_pointer() == 4U &&
          wrapped_ring_wait_poll_reads == 2U,
          "wrapped ring WAIT resumes across boundary and consumes all six DWORDs");

    // A failed guest RPTR publication must not commit the scheduler's
    // WAIT-pending latch. The read cursor remains on the packet for retry.
    auto failed_wait_writeback_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& failed_wait_writeback_gpu = *failed_wait_writeback_gpu_storage;
    constexpr std::uint32_t failed_wait_rptr_address = 0x7100U;
    check(failed_wait_writeback_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, ring_wait_base) &&
          failed_wait_writeback_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 2U) &&
          failed_wait_writeback_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          failed_wait_writeback_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 6U) &&
          failed_wait_writeback_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_addr_index,
              failed_wait_rptr_address),
          "configures ring WAIT_REG_MEM with RPTR writeback");
    const auto reject_wait_rptr_writeback = [&](std::uint64_t address,
                                                 std::uint32_t) {
        return address != failed_wait_rptr_address;
    };
    ring_wait_memory_value = 0U;
    check(!failed_wait_writeback_gpu.process_ring_buffer(
              ring_wait_reader, reject_wait_rptr_writeback) &&
          !failed_wait_writeback_gpu.wait_pending() &&
          failed_wait_writeback_gpu.ring_buffer_read_pointer() == 0U,
          "failed WAIT_REG_MEM RPTR writeback does not commit pending state");

    // The aggregate DWORD limit also needs a node-count limit: a stream
    // containing thousands of one-DWORD children must not create unbounded
    // recursive preflight bookkeeping.
    struct IndirectFanoutMemory {
        std::vector<std::uint32_t> parent{};
        std::size_t child_reads{0U};
    } indirect_fanout_memory;
    constexpr std::uint32_t fanout_parent_base = 0x10000U;
    constexpr std::uint32_t fanout_child_base = 0x400000U;
    constexpr std::size_t fanout_child_count = 4096U;
    indirect_fanout_memory.parent.resize(fanout_child_count * 3U);
    for (std::size_t i = 0U; i < fanout_child_count; ++i) {
        const auto offset = i * 3U;
        indirect_fanout_memory.parent[offset] =
            (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U);
        indirect_fanout_memory.parent[offset + 1U] =
            fanout_child_base + static_cast<std::uint32_t>(i * 4U);
        indirect_fanout_memory.parent[offset + 2U] = 1U;
    }
    auto indirect_fanout_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_fanout_processor = *indirect_fanout_processor_storage;
    indirect_fanout_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* memory = static_cast<IndirectFanoutMemory*>(context);
            if (address >= fanout_parent_base &&
                address < fanout_parent_base +
                    memory->parent.size() * sizeof(std::uint32_t)) {
                value = memory->parent[
                    (address - fanout_parent_base) / sizeof(std::uint32_t)];
                return true;
            }
            if (address >= fanout_child_base &&
                address < fanout_child_base + fanout_child_count * 4U) {
                ++memory->child_reads;
                value = 0x80000000U;
                return true;
            }
            return false;
        }, &indirect_fanout_memory);
    const std::array<std::uint32_t, 3> indirect_fanout_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        fanout_parent_base,
        static_cast<std::uint32_t>(indirect_fanout_memory.parent.size())};
    check(!indirect_fanout_processor.execute_stream(
              indirect_fanout_submission) &&
          indirect_fanout_memory.child_reads == 4095U,
          "rejects excessive indirect-buffer fan-out before reading child 4096");

    // Exactly 4096 nodes (one root plus 4095 children) is valid.
    // Execution must not charge descendants against the preflight budget
    // a second time.
    struct IndirectFanoutBoundaryMemory {
        std::vector<std::uint32_t> parent{};
        std::size_t child_reads{0U};
    } indirect_fanout_boundary_memory;
    constexpr std::size_t fanout_boundary_children = 4095U;
    indirect_fanout_boundary_memory.parent.resize(
        fanout_boundary_children * 3U);
    for (std::size_t i = 0U; i < fanout_boundary_children; ++i) {
        const auto offset = i * 3U;
        indirect_fanout_boundary_memory.parent[offset] =
            (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U);
        indirect_fanout_boundary_memory.parent[offset + 1U] =
            fanout_child_base + static_cast<std::uint32_t>(i * 4U);
        indirect_fanout_boundary_memory.parent[offset + 2U] = 1U;
    }
    auto indirect_fanout_boundary_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_fanout_boundary_processor = *indirect_fanout_boundary_processor_storage;
    indirect_fanout_boundary_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* memory =
                static_cast<IndirectFanoutBoundaryMemory*>(context);
            if (address >= fanout_parent_base &&
                address < fanout_parent_base +
                    memory->parent.size() * sizeof(std::uint32_t)) {
                value = memory->parent[
                    (address - fanout_parent_base) / sizeof(std::uint32_t)];
                return true;
            }
            if (address >= fanout_child_base &&
                address < fanout_child_base + fanout_boundary_children * 4U) {
                ++memory->child_reads;
                value = 0x80000000U;
                return true;
            }
            return false;
        }, &indirect_fanout_boundary_memory);
    const std::array<std::uint32_t, 3> indirect_fanout_boundary_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        fanout_parent_base,
        static_cast<std::uint32_t>(
            indirect_fanout_boundary_memory.parent.size())};
    check(indirect_fanout_boundary_processor.execute_stream(
              indirect_fanout_boundary_submission) &&
          indirect_fanout_boundary_memory.child_reads ==
              fanout_boundary_children,
          "executes the maximum allowed 4096-node indirect tree from cached child streams");

    // The node budget applies to the whole primary command stream, not
    // separately to each top-level indirect-buffer call.
    struct TopLevelIndirectBudgetMemory {
        std::size_t reads{0U};
    } top_level_indirect_budget_memory{};
    auto top_level_indirect_budget_processor_storage = std::make_unique<XenosCommandProcessor>();
    auto& top_level_indirect_budget_processor = *top_level_indirect_budget_processor_storage;
    top_level_indirect_budget_processor.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* memory =
                static_cast<TopLevelIndirectBudgetMemory*>(context);
            if (address != 0x9000U) return false;
            ++memory->reads;
            value = 0x80000000U;
            return true;
        }, &top_level_indirect_budget_memory);
    std::vector<std::uint32_t> many_top_level_indirects;
    constexpr std::size_t maximum_indirect_nodes = 4096U;
    many_top_level_indirects.reserve((maximum_indirect_nodes + 1U) * 3U);
    for (std::size_t i = 0U; i < maximum_indirect_nodes + 1U; ++i) {
        many_top_level_indirects.push_back(
            (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U));
        many_top_level_indirects.push_back(0x9000U);
        many_top_level_indirects.push_back(1U);
    }
    check(!top_level_indirect_budget_processor.execute_stream(
              many_top_level_indirects) &&
          top_level_indirect_budget_memory.reads == maximum_indirect_nodes,
          "rejects the next top-level indirect call before reading its buffer");

    // Aggregate indirect traffic is bounded across all IB packets handled
    // during one ring service pass, not reset for each top-level packet.
    struct RingIndirectBudgetMemory {
        std::array<std::uint32_t, 6> ring{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x20000U, 600000U,
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x300000U, 500000U};
        std::size_t first_reads{0U};
        std::size_t second_reads{0U};
    } ring_indirect_budget_memory{};
    auto ring_indirect_budget_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& ring_indirect_budget_gpu = *ring_indirect_budget_gpu_storage;
    constexpr std::uint32_t budget_ring_base = 0x1000U;
    check(ring_indirect_budget_gpu.write_register(
              XenosCommandProcessor::cp_rb_base_index, budget_ring_base) &&
          ring_indirect_budget_gpu.write_register(
              XenosCommandProcessor::cp_rb_cntl_index, 1U) &&
          ring_indirect_budget_gpu.write_register(
              XenosCommandProcessor::cp_rb_rptr_index, 0U) &&
          ring_indirect_budget_gpu.write_register(
              XenosCommandProcessor::cp_rb_wptr_index, 6U),
          "configures ring for aggregate indirect traffic budget regression");
    const auto read_ring_indirect_budget = [](
        void* context, std::uint64_t address, std::uint32_t& value) noexcept {
        auto* memory = static_cast<RingIndirectBudgetMemory*>(context);
        if (address >= budget_ring_base &&
            address < budget_ring_base + memory->ring.size() * 4U) {
            value = memory->ring[(address - budget_ring_base) / 4U];
            return true;
        }
        if (address >= 0x20000U &&
            address < 0x20000U + 600000U * sizeof(std::uint32_t)) {
            ++memory->first_reads;
            value = 0x80000000U;
            return true;
        }
        if (address >= 0x300000U &&
            address < 0x300000U + 500000U * sizeof(std::uint32_t)) {
            ++memory->second_reads;
            value = 0x80000000U;
            return true;
        }
        return false;
    };
    const auto write_ring_indirect_budget = [](
        std::uint64_t, std::uint32_t) noexcept { return true; };
    check(!ring_indirect_budget_gpu.process_ring_buffer(
              [&](std::uint64_t address, std::uint32_t& value) noexcept {
                  return read_ring_indirect_budget(
                      &ring_indirect_budget_memory, address, value);
              }, write_ring_indirect_budget) &&
          ring_indirect_budget_memory.first_reads == 600000U &&
          ring_indirect_budget_memory.second_reads == 0U &&
          ring_indirect_budget_gpu.ring_buffer_read_pointer() == 3U,
          "rejects second ring IB before fetching it when aggregate DWORD budget is exhausted");


    // A satisfied WAIT_REG_MEM inside an indirect buffer must allow the
    // remainder of that buffer to execute in order. The event write is an
    // observable side effect proving that the nested stream was not rejected.
    struct IndirectWaitMemory {
        std::array<std::uint32_t, 10> child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x11000U, 0xA5A55A5AU, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x12000U, 0xC001D00DU};
        std::uint32_t poll_value{0xA5A55A5AU};
        std::uint32_t event_value{0U};
        std::size_t poll_reads{0U};
        std::size_t event_writes{0U};
    } indirect_wait_memory;
    auto indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& indirect_wait_gpu = *indirect_wait_gpu_storage;
    constexpr std::uint32_t indirect_wait_child_address = 0x10000U;
    indirect_wait_gpu.set_physical_read(
        [](void* context, std::uint32_t address,
           std::uint32_t& value) noexcept {
            auto* memory = static_cast<IndirectWaitMemory*>(context);
            if (address >= indirect_wait_child_address &&
                address < indirect_wait_child_address +
                    memory->child.size() * sizeof(std::uint32_t)) {
                value = memory->child[
                    (address - indirect_wait_child_address) / 4U];
                return true;
            }
            if (address == 0x11000U) {
                ++memory->poll_reads;
                value = memory->poll_value;
                return true;
            }
            return false;
        }, &indirect_wait_memory);
    indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t value) noexcept {
            auto* memory = static_cast<IndirectWaitMemory*>(context);
            if (address != 0x12000U) return false;
            ++memory->event_writes;
            memory->event_value = value;
            return true;
        }, &indirect_wait_memory);
    const std::array<std::uint32_t, 3> indirect_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        indirect_wait_child_address,
        static_cast<std::uint32_t>(indirect_wait_memory.child.size())};
    const auto read_indirect_wait = [&](std::uint64_t address,
                                         std::uint32_t& value) {
        if (address >= indirect_wait_child_address &&
            address < indirect_wait_child_address +
                indirect_wait_memory.child.size() * sizeof(std::uint32_t)) {
            value = indirect_wait_memory.child[
                (address - indirect_wait_child_address) / 4U];
            return true;
        }
        if (address == 0x11000U) {
            ++indirect_wait_memory.poll_reads;
            value = indirect_wait_memory.poll_value;
            return true;
        }
        return false;
    };
    check(indirect_wait_gpu.execute_stream_with_memory(
              indirect_wait_submission, read_indirect_wait) &&
          indirect_wait_memory.poll_reads == 1U &&
          indirect_wait_memory.event_writes == 1U &&
          indirect_wait_memory.event_value == 0xC001D00DU,
          "satisfied WAIT_REG_MEM inside an indirect buffer continues to its event exactly once");


    // When a nested WAIT is the first command, a blocked attempt must
    // produce no later child side effects; retrying after the guest condition
    // changes must then execute the event exactly once.
    struct BlockedIndirectWaitMemory {
        std::array<std::uint32_t, 10> child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x15000U, 0x2468ACE0U, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x16000U, 0xFACEB00CU};
        std::uint32_t poll_value{0U};
        std::uint32_t event_value{0U};
        std::size_t event_writes{0U};
        std::size_t child_dword_reads{0U};
    } blocked_indirect_wait_memory;
    auto blocked_indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& blocked_indirect_wait_gpu = *blocked_indirect_wait_gpu_storage;
    constexpr std::uint32_t blocked_indirect_wait_child_address = 0x17000U;
    blocked_indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t value) noexcept {
            auto* memory = static_cast<BlockedIndirectWaitMemory*>(context);
            if (address != 0x16000U) return false;
            memory->event_value = value;
            ++memory->event_writes;
            return true;
        }, &blocked_indirect_wait_memory);
    const auto read_blocked_indirect_wait =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= blocked_indirect_wait_child_address &&
                address < blocked_indirect_wait_child_address +
                    blocked_indirect_wait_memory.child.size() * 4U) {
                value = blocked_indirect_wait_memory.child[
                    (address - blocked_indirect_wait_child_address) / 4U];
                ++blocked_indirect_wait_memory.child_dword_reads;
                return true;
            }
            if (address == 0x15000U) {
                value = blocked_indirect_wait_memory.poll_value;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 3> blocked_indirect_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        blocked_indirect_wait_child_address,
        static_cast<std::uint32_t>(
            blocked_indirect_wait_memory.child.size())};
    check(blocked_indirect_wait_gpu.execute_stream_result(
              blocked_indirect_wait_submission,
              read_blocked_indirect_wait) ==
              XenosCommandProcessor::StreamResult::Pending &&
          blocked_indirect_wait_gpu.wait_pending() &&
          blocked_indirect_wait_memory.event_writes == 0U &&
          blocked_indirect_wait_memory.child_dword_reads ==
              blocked_indirect_wait_memory.child.size(),
          "nested indirect WAIT caches child words without side effects");
    // Mutating guest command RAM while suspended must not replace the
    // already-preflighted root buffer on resume.
    blocked_indirect_wait_memory.child[8] = 0x18000U;
    blocked_indirect_wait_memory.child[9] = 0xDEADBEEFU;
    blocked_indirect_wait_memory.poll_value = 0x2468ACE0U;
    check(blocked_indirect_wait_gpu.execute_stream_result(
              blocked_indirect_wait_submission,
              read_blocked_indirect_wait) ==
              XenosCommandProcessor::StreamResult::Completed &&
          !blocked_indirect_wait_gpu.wait_pending() &&
          blocked_indirect_wait_memory.event_writes == 1U &&
          blocked_indirect_wait_memory.event_value == 0xFACEB00CU &&
          blocked_indirect_wait_memory.child_dword_reads ==
              blocked_indirect_wait_memory.child.size(),
          "nested indirect WAIT resumes cached child words without rereading guest memory");

    // A blocked WAIT after a side-effecting command must be discovered
    // before dispatch: retrying may then execute the earlier command once,
    // rather than duplicating a write committed by the first attempt.
    struct PreflightIndirectWaitMemory {
        std::array<std::uint32_t, 14> child{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x1B000U, 0x11112222U,
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x1C000U, 0xAABBCCDDU, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x1D000U, 0x33334444U};
        std::uint32_t poll_value{0U};
        std::size_t first_writes{0U};
        std::size_t second_writes{0U};
    } preflight_indirect_wait_memory;
    auto preflight_indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& preflight_indirect_wait_gpu = *preflight_indirect_wait_gpu_storage;
    constexpr std::uint32_t preflight_indirect_child_address = 0x1E000U;
    preflight_indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory =
                static_cast<PreflightIndirectWaitMemory*>(context);
            if (address == 0x1B000U) {
                ++memory->first_writes;
                return true;
            }
            if (address == 0x1D000U) {
                ++memory->second_writes;
                return true;
            }
            return false;
        }, &preflight_indirect_wait_memory);
    const auto read_preflight_indirect_wait =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= preflight_indirect_child_address &&
                address < preflight_indirect_child_address +
                    preflight_indirect_wait_memory.child.size() * 4U) {
                value = preflight_indirect_wait_memory.child[
                    (address - preflight_indirect_child_address) / 4U];
                return true;
            }
            if (address == 0x1C000U) {
                value = preflight_indirect_wait_memory.poll_value;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 3> preflight_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        preflight_indirect_child_address,
        static_cast<std::uint32_t>(
            preflight_indirect_wait_memory.child.size())};
    check(!preflight_indirect_wait_gpu.execute_stream_with_memory(
              preflight_indirect_submission,
              read_preflight_indirect_wait) &&
          preflight_indirect_wait_memory.first_writes == 0U &&
          preflight_indirect_wait_memory.second_writes == 0U,
          "blocked nested WAIT is preflighted before earlier child side effects");
    preflight_indirect_wait_memory.poll_value = 0xAABBCCDDU;
    check(preflight_indirect_wait_gpu.execute_stream_with_memory(
              preflight_indirect_submission,
              read_preflight_indirect_wait) &&
          preflight_indirect_wait_memory.first_writes == 1U &&
          preflight_indirect_wait_memory.second_writes == 1U,
          "satisfied nested WAIT retry commits each surrounding event exactly once");

    // Multiple top-level indirect submissions share one staged-child
    // vector. WAIT preflight for the second tree must begin at its own child
    // offset rather than accidentally revisiting the first tree's child.
    struct MultipleIndirectWaitMemory {
        std::array<std::uint32_t, 3> first_parent{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x22000U, 4U};
        std::array<std::uint32_t, 4> first_child{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x25000U, 0x1111U};
        std::array<std::uint32_t, 3> second_parent{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x24000U, 10U};
        std::array<std::uint32_t, 10> second_child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x27000U, 0x55667788U, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x26000U, 0x2222U};
        std::size_t first_writes{0U};
        std::size_t second_writes{0U};
        std::size_t poll_reads{0U};
    } multiple_indirect_wait_memory;
    auto multiple_indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& multiple_indirect_wait_gpu = *multiple_indirect_wait_gpu_storage;
    multiple_indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory = static_cast<MultipleIndirectWaitMemory*>(context);
            if (address == 0x25000U) {
                ++memory->first_writes;
                return true;
            }
            if (address == 0x26000U) {
                ++memory->second_writes;
                return true;
            }
            return false;
        }, &multiple_indirect_wait_memory);
    const auto read_multiple_indirect_wait =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            const auto read_region = [&](std::uint32_t base, const auto& words) {
                if (address < base ||
                    address >= static_cast<std::uint64_t>(base) +
                        words.size() * 4U)
                    return false;
                value = words[(address - base) / 4U];
                return true;
            };
            if (read_region(0x21000U, multiple_indirect_wait_memory.first_parent) ||
                read_region(0x22000U, multiple_indirect_wait_memory.first_child) ||
                read_region(0x23000U, multiple_indirect_wait_memory.second_parent) ||
                read_region(0x24000U, multiple_indirect_wait_memory.second_child))
                return true;
            if (address == 0x27000U) {
                ++multiple_indirect_wait_memory.poll_reads;
                value = 0x55667788U;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 6> multiple_indirect_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x21000U, 3U,
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x23000U, 3U};
    check(multiple_indirect_wait_gpu.execute_stream_with_memory(
              multiple_indirect_wait_submission,
              read_multiple_indirect_wait) &&
          multiple_indirect_wait_memory.first_writes == 1U &&
          multiple_indirect_wait_memory.second_writes == 1U &&
          multiple_indirect_wait_memory.poll_reads == 1U,
          "WAIT preflight uses the correct staged-child range and polls once across top-level indirect buffers");

    // A malformed trailing packet in a staged indirect child must be
    // rejected during whole-tree preflight, before an earlier event write
    // can escape. Retrying such a submission must never duplicate that write.
    struct MalformedIndirectChildMemory {
        std::array<std::uint32_t, 5> child{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x13000U, 0xBAD0C0DEU,
            (3U << 30U) | (4U << 16U) |
                XenosCommandProcessor::native_pm4_nop_opcode};
        std::size_t event_writes{0U};
    } malformed_indirect_child_memory;
    auto malformed_indirect_child_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& malformed_indirect_child_gpu = *malformed_indirect_child_gpu_storage;
    constexpr std::uint32_t malformed_indirect_child_address = 0x14000U;
    malformed_indirect_child_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory =
                static_cast<MalformedIndirectChildMemory*>(context);
            if (address != 0x13000U) return false;
            ++memory->event_writes;
            return true;
        }, &malformed_indirect_child_memory);
    const auto read_malformed_indirect_child =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address < malformed_indirect_child_address ||
                address >= malformed_indirect_child_address +
                    malformed_indirect_child_memory.child.size() * 4U)
                return false;
            value = malformed_indirect_child_memory.child[
                (address - malformed_indirect_child_address) / 4U];
            return true;
        };
    const std::array<std::uint32_t, 3> malformed_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        malformed_indirect_child_address,
        static_cast<std::uint32_t>(
            malformed_indirect_child_memory.child.size())};
    check(!malformed_indirect_child_gpu.execute_stream_with_memory(
              malformed_indirect_submission,
              read_malformed_indirect_child) &&
          malformed_indirect_child_memory.event_writes == 0U,
          "malformed trailing indirect-child packet is rejected before earlier event side effects");

    
    // A valid parent command followed by a malformed nested child must also
    // be rejected before the parent's event write is dispatched.
    struct MalformedNestedIndirectMemory {
        std::array<std::uint32_t, 7> parent{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x17000U, 0xFACEB00CU,
            (3U << 30U) | (1U << 16U) |
                XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U,
            0x16000U, 1U};
        std::uint32_t malformed_child{
            (3U << 30U) | (4U << 16U) |
                XenosCommandProcessor::native_pm4_nop_opcode};
        std::size_t event_writes{0U};
    } malformed_nested_indirect_memory;
    auto malformed_nested_indirect_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& malformed_nested_indirect_gpu = *malformed_nested_indirect_gpu_storage;
    constexpr std::uint32_t malformed_nested_parent_address = 0x15000U;
    malformed_nested_indirect_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory =
                static_cast<MalformedNestedIndirectMemory*>(context);
            if (address != 0x17000U) return false;
            ++memory->event_writes;
            return true;
        }, &malformed_nested_indirect_memory);
    const auto read_malformed_nested_indirect =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= malformed_nested_parent_address &&
                address < malformed_nested_parent_address +
                    malformed_nested_indirect_memory.parent.size() * 4U) {
                value = malformed_nested_indirect_memory.parent[
                    (address - malformed_nested_parent_address) / 4U];
                return true;
            }
            if (address == 0x16000U) {
                value = malformed_nested_indirect_memory.malformed_child;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 3> malformed_nested_submission_late{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        malformed_nested_parent_address,
        static_cast<std::uint32_t>(
            malformed_nested_indirect_memory.parent.size())};
    check(!malformed_nested_indirect_gpu.execute_stream_with_memory(
              malformed_nested_submission_late,
              read_malformed_nested_indirect) &&
          malformed_nested_indirect_memory.event_writes == 0U,
          "malformed nested indirect child is rejected before parent event side effects");

    // Exercise every WAIT_REG_MEM comparison selector through the public
    // evaluator. Use register space here so the test isolates comparison
    // semantics from guest-memory addressing and endian conversion.
    auto wait_compare_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& wait_compare_gpu = *wait_compare_gpu_storage;
    constexpr std::uint16_t wait_compare_register = 0x0100U;
    check(wait_compare_gpu.write_register(wait_compare_register, 10U),
          "sets WAIT_REG_MEM comparison source register");
    const std::array<std::uint32_t, 5> wait_compare_payload{
        0U, wait_compare_register, 10U, 0xFFFFFFFFU, 0U};
    Pm4PacketView wait_compare_packet{};
    wait_compare_packet.type = Pm4PacketType::Type3;
    wait_compare_packet.opcode =
        XenosCommandProcessor::native_pm4_wait_reg_mem_opcode;
    wait_compare_packet.payload = wait_compare_payload;
    constexpr std::array<bool, 8> wait_compare_expected{
        false, false, true, true, false, true, false, true};
    for (std::uint32_t comparison = 0U; comparison < 8U; ++comparison) {
        auto payload = wait_compare_payload;
        payload[0] = comparison;
        wait_compare_packet.payload = payload;
        bool matched = false;
        const auto result = wait_compare_gpu.evaluate_wait_reg_mem(
            wait_compare_packet,
            [](std::uint64_t, std::uint32_t&) noexcept { return false; },
            matched);
        check(result == (wait_compare_expected[comparison]
                             ? XenosCommandProcessor::WaitResult::Satisfied
                             : XenosCommandProcessor::WaitResult::Pending) &&
              matched == wait_compare_expected[comparison],
              "WAIT_REG_MEM comparison selector " +
                  std::to_string(comparison) + " returns expected condition");
    }


    // Memory-space WAIT_REG_MEM uses address[1:0] as the Xenos endian
    // selector while issuing the physical read at the aligned DWORD address.
    constexpr std::array<std::uint32_t, 4> wait_endian_expected{
        0x11223344U, 0x22114433U, 0x44332211U, 0x33441122U};
    std::size_t wait_endian_reads = 0U;
    for (std::uint32_t endian = 0U; endian < 4U; ++endian) {
        const std::array<std::uint32_t, 5> payload{
            0x13U, 0x2000U | endian, wait_endian_expected[endian],
            0xFFFFFFFFU, 0U};
        Pm4PacketView packet{};
        packet.type = Pm4PacketType::Type3;
        packet.opcode = XenosCommandProcessor::native_pm4_wait_reg_mem_opcode;
        packet.payload = payload;
        bool matched = false;
        const auto result = wait_compare_gpu.evaluate_wait_reg_mem(
            packet,
            [&](std::uint64_t address, std::uint32_t& value) noexcept {
                ++wait_endian_reads;
                if (address != 0x2000U) return false;
                value = 0x11223344U;
                return true;
            },
            matched);
        check(result == XenosCommandProcessor::WaitResult::Satisfied &&
              matched,
              "memory WAIT_REG_MEM applies Xenos endian mode " +
                  std::to_string(endian));
    }
    check(wait_endian_reads == 4U,
          "memory WAIT_REG_MEM reads one aligned DWORD per endian mode");

    // A failed physical poll and malformed packet metadata are errors, not
    // unsatisfied waits; neither condition may be mistaken for a scheduler wait.
    auto failed_memory_payload = std::array<std::uint32_t, 5>{
        0x13U, 0x2000U, 0U, 0xFFFFFFFFU, 0U};
    Pm4PacketView failed_memory_wait{};
    failed_memory_wait.type = Pm4PacketType::Type3;
    failed_memory_wait.opcode =
        XenosCommandProcessor::native_pm4_wait_reg_mem_opcode;
    failed_memory_wait.payload = failed_memory_payload;
    bool failed_memory_matched = true;
    check(wait_compare_gpu.evaluate_wait_reg_mem(
              failed_memory_wait,
              [](std::uint64_t, std::uint32_t&) noexcept { return false; },
              failed_memory_matched) ==
              XenosCommandProcessor::WaitResult::Error &&
          !failed_memory_matched,
          "failed memory WAIT_REG_MEM read is reported as an error");
    failed_memory_wait.predicate = true;
    check(wait_compare_gpu.evaluate_wait_reg_mem(
              failed_memory_wait,
              [](std::uint64_t, std::uint32_t&) noexcept { return true; },
              failed_memory_matched) ==
              XenosCommandProcessor::WaitResult::Error,
          "predicated WAIT_REG_MEM is rejected by the evaluator");


    // A failed guest-memory poll inside an indirect tree is an error, not a
    // pending scheduler condition. Whole-tree preflight must reject it before
    // dispatching an earlier EVENT_WRITE_SHD from that same tree.
    struct FailedIndirectWaitMemory {
        std::array<std::uint32_t, 10> child{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x31000U, 0x12345678U,
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x32000U, 0xCAFEBABEU, 0xFFFFFFFFU, 0U};
        std::size_t event_writes{0U};
    } failed_indirect_wait_memory;
    auto failed_indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& failed_indirect_wait_gpu = *failed_indirect_wait_gpu_storage;
    constexpr std::uint32_t failed_indirect_wait_child_address = 0x33000U;
    failed_indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory = static_cast<FailedIndirectWaitMemory*>(context);
            if (address != 0x31000U) return false;
            ++memory->event_writes;
            return true;
        }, &failed_indirect_wait_memory);
    const auto read_failed_indirect_wait =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= failed_indirect_wait_child_address &&
                address < failed_indirect_wait_child_address +
                    failed_indirect_wait_memory.child.size() * 4U) {
                value = failed_indirect_wait_memory.child[
                    (address - failed_indirect_wait_child_address) / 4U];
                return true;
            }
            if (address == 0x32000U) return false;
            return false;
        };
    const std::array<std::uint32_t, 3> failed_indirect_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        failed_indirect_wait_child_address,
        static_cast<std::uint32_t>(
            failed_indirect_wait_memory.child.size())};
    check(!failed_indirect_wait_gpu.execute_stream_with_memory(
              failed_indirect_wait_submission, read_failed_indirect_wait) &&
          !failed_indirect_wait_gpu.wait_pending() &&
          failed_indirect_wait_memory.event_writes == 0U,
          "failed nested WAIT memory read remains an error, not pending, before event side effects");

    // The stream API exposes WAIT as a scheduler result instead of
    // collapsing it together with malformed packets and failed memory reads.
    auto stream_result_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& stream_result_gpu = *stream_result_gpu_storage;
    const std::array<std::uint32_t, 6> stream_result_wait{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x4000U, 0xAABBCCDDU, 0xFFFFFFFFU, 0U};
    std::uint32_t stream_result_value = 0U;
    const auto read_stream_result = [&](std::uint64_t address,
                                        std::uint32_t& value) noexcept {
        if (address != 0x4000U) return false;
        value = stream_result_value;
        return true;
    };
    check(stream_result_gpu.execute_stream_result(
              stream_result_wait, read_stream_result) ==
              XenosCommandProcessor::StreamResult::Pending &&
          stream_result_gpu.wait_pending(),
          "top-level WAIT_REG_MEM reports scheduler Pending");
    const auto pending_stream_usage = stream_result_gpu.memory_usage();
    check(pending_stream_usage.used_bytes >=
              stream_result_wait.size() * sizeof(std::uint32_t) &&
          pending_stream_usage.reserved_bytes >=
              pending_stream_usage.used_bytes,
          "GPU memory accounting includes retained suspended primary command words");

    stream_result_value = 0xAABBCCDDU;
    check(stream_result_gpu.execute_stream_result(
              stream_result_wait, read_stream_result) ==
              XenosCommandProcessor::StreamResult::Completed &&
          !stream_result_gpu.wait_pending(),
          "top-level WAIT_REG_MEM completes and clears pending state when satisfied");
    check(stream_result_gpu.execute_stream_result(
              stream_result_wait,
              [](std::uint64_t, std::uint32_t&) noexcept { return false; }) ==
              XenosCommandProcessor::StreamResult::Error &&
          !stream_result_gpu.wait_pending(),
          "top-level WAIT_REG_MEM read failure reports Error, not Pending");

    // A scheduler must not accidentally replace a suspended submission
    // with a different command stream. Reject the mismatch, but preserve the
    // original continuation so the caller can retry it after the wait changes.
    auto mismatched_resume_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& mismatched_resume_gpu = *mismatched_resume_gpu_storage;
    std::uint32_t mismatched_resume_poll = 0U;
    const auto read_mismatched_resume =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address != 0x4050U) return false;
            value = mismatched_resume_poll;
            return true;
        };
    const std::array<std::uint32_t, 6> mismatched_resume_wait{
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x4050U, 0x12345678U, 0xFFFFFFFFU, 0U};
    auto altered_resume_wait = mismatched_resume_wait;
    altered_resume_wait[3] = 0x87654321U;
    check(mismatched_resume_gpu.execute_stream_result(
              mismatched_resume_wait, read_mismatched_resume) ==
              XenosCommandProcessor::StreamResult::Pending &&
          mismatched_resume_gpu.wait_pending(),
          "initial submission is retained while its WAIT is blocked");
    check(mismatched_resume_gpu.execute_stream_result(
              altered_resume_wait, read_mismatched_resume) ==
              XenosCommandProcessor::StreamResult::Error &&
          mismatched_resume_gpu.wait_pending(),
          "different command stream is rejected without discarding the pending submission");
    mismatched_resume_poll = 0x12345678U;
    check(mismatched_resume_gpu.execute_stream_result(
              mismatched_resume_wait, read_mismatched_resume) ==
              XenosCommandProcessor::StreamResult::Completed &&
          !mismatched_resume_gpu.wait_pending(),
          "original pending stream remains resumable after a mismatched retry");

    // A suspended primary stream resumes at WAIT_REG_MEM rather than
    // replaying command packets that already produced guest-visible effects.
    struct ResumableStreamMemory {
        std::uint32_t poll_value{0U};
        std::size_t before_wait_writes{0U};
        std::size_t after_wait_writes{0U};
    } resumable_stream_memory;
    auto resumable_stream_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& resumable_stream_gpu = *resumable_stream_gpu_storage;
    resumable_stream_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory = static_cast<ResumableStreamMemory*>(context);
            if (address == 0x4100U) {
                ++memory->before_wait_writes;
                return true;
            }
            if (address == 0x4200U) {
                ++memory->after_wait_writes;
                return true;
            }
            return false;
        }, &resumable_stream_memory);
    const std::array<std::uint32_t, 14> resumable_stream{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x4100U, 0x1111U,
        (3U << 30U) | (4U << 16U) |
            (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
        0x13U, 0x4000U, 0xAABBCCDDU, 0xFFFFFFFFU, 0U,
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x4200U, 0x2222U};
    const auto read_resumable_stream = [&](std::uint64_t address,
                                           std::uint32_t& value) noexcept {
        if (address != 0x4000U) return false;
        value = resumable_stream_memory.poll_value;
        return true;
    };
    check(resumable_stream_gpu.execute_stream_result(
              resumable_stream, read_resumable_stream) ==
              XenosCommandProcessor::StreamResult::Pending &&
          resumable_stream_memory.before_wait_writes == 1U &&
          resumable_stream_memory.after_wait_writes == 0U,
          "primary stream suspends at WAIT after committing preceding event once");
    resumable_stream_memory.poll_value = 0xAABBCCDDU;
    check(resumable_stream_gpu.execute_stream_result(
              resumable_stream, read_resumable_stream) ==
              XenosCommandProcessor::StreamResult::Completed &&
          resumable_stream_memory.before_wait_writes == 1U &&
          resumable_stream_memory.after_wait_writes == 1U,
          "primary stream resumes after WAIT without replaying preceding event");

    // A different submission must not replace a suspended continuation;
    // the original stream remains resumable until explicitly cancelled.
    auto guarded_resume_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& guarded_resume_gpu = *guarded_resume_gpu_storage;
    std::uint32_t guarded_poll_value = 0U;
    const auto read_guarded_resume = [&](std::uint64_t address,
                                         std::uint32_t& value) noexcept {
        if (address != 0x4000U) return false;
        value = guarded_poll_value;
        return true;
    };
    check(guarded_resume_gpu.execute_stream_result(
              stream_result_wait, read_guarded_resume) ==
              XenosCommandProcessor::StreamResult::Pending,
          "primary WAIT submission enters pending state");
    auto replacement_stream = stream_result_wait;
    replacement_stream.back() ^= 1U;
    check(guarded_resume_gpu.execute_stream_result(
              replacement_stream, read_guarded_resume) ==
              XenosCommandProcessor::StreamResult::Error &&
          guarded_resume_gpu.wait_pending(),
          "different primary stream is rejected without discarding pending continuation");
    guarded_poll_value = 0xAABBCCDDU;
    check(guarded_resume_gpu.execute_stream_result(
              stream_result_wait, read_guarded_resume) ==
              XenosCommandProcessor::StreamResult::Completed &&
          !guarded_resume_gpu.wait_pending(),
          "original primary stream remains resumable after mismatched submission");

    guarded_poll_value = 0U;
    check(guarded_resume_gpu.execute_stream_result(
              stream_result_wait, read_guarded_resume) ==
              XenosCommandProcessor::StreamResult::Pending,
          "primary stream can suspend again after prior completion");
    const auto retained_before_cancel =
        guarded_resume_gpu.memory_usage().reserved_bytes;
    guarded_resume_gpu.cancel_pending_stream();
    const auto retained_after_cancel =
        guarded_resume_gpu.memory_usage().reserved_bytes;
    check(!guarded_resume_gpu.wait_pending() &&
          retained_before_cancel >= retained_after_cancel +
              stream_result_wait.size() * sizeof(std::uint32_t),
          "explicit cancellation clears pending state and releases its command storage");
    guarded_poll_value = 0xAABBCCDDU;
    check(guarded_resume_gpu.execute_stream_result(
              stream_result_wait, read_guarded_resume) ==
              XenosCommandProcessor::StreamResult::Completed,
          "new submission executes after pending stream cancellation");

    // A nested indirect WAIT suspends at its parent IB packet. Commands
    // committed earlier in the primary stream must not replay when the
    // scheduler retries that same primary submission.
    struct PrimaryBeforeIndirectWaitMemory {
        std::uint32_t poll_value{0U};
        std::size_t primary_before{0U};
        std::size_t child_after_wait{0U};
        std::size_t primary_after{0U};
        std::array<std::uint32_t, 10> child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x4500U, 0xA1B2C3D4U, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x4400U, 0x2222U};
    } primary_before_indirect_memory;
    auto primary_before_indirect_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& primary_before_indirect_gpu = *primary_before_indirect_gpu_storage;
    primary_before_indirect_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory =
                static_cast<PrimaryBeforeIndirectWaitMemory*>(context);
            if (address == 0x4300U) {
                ++memory->primary_before;
                return true;
            }
            if (address == 0x4400U) {
                ++memory->child_after_wait;
                return true;
            }
            if (address == 0x4600U) {
                ++memory->primary_after;
                return true;
            }
            return false;
        }, &primary_before_indirect_memory);
    constexpr std::uint32_t primary_before_indirect_child_address = 0x4700U;
    const auto read_primary_before_indirect = [&](std::uint64_t address,
                                                    std::uint32_t& value) noexcept {
        if (address >= primary_before_indirect_child_address &&
            address < primary_before_indirect_child_address +
                primary_before_indirect_memory.child.size() * 4U) {
            value = primary_before_indirect_memory.child[
                (address - primary_before_indirect_child_address) / 4U];
            return true;
        }
        if (address == 0x4500U) {
            value = primary_before_indirect_memory.poll_value;
            return true;
        }
        return false;
    };
    const std::array<std::uint32_t, 11> primary_before_indirect_submission{
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x4300U, 0x1111U,
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        primary_before_indirect_child_address,
        static_cast<std::uint32_t>(
            primary_before_indirect_memory.child.size()),
        (3U << 30U) | (2U << 16U) |
            (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
        0U, 0x4600U, 0x3333U};
    check(primary_before_indirect_gpu.execute_stream_result(
              primary_before_indirect_submission,
              read_primary_before_indirect) ==
              XenosCommandProcessor::StreamResult::Pending &&
          primary_before_indirect_memory.primary_before == 1U &&
          primary_before_indirect_memory.child_after_wait == 0U &&
          primary_before_indirect_memory.primary_after == 0U,
          "nested indirect WAIT suspends after the preceding primary command");
    // Repeated scheduler polling while the nested condition is false
    // must not replay the primary prefix or dispatch child/post-wait effects.
    check(primary_before_indirect_gpu.execute_stream_result(
              primary_before_indirect_submission,
              read_primary_before_indirect) ==
              XenosCommandProcessor::StreamResult::Pending &&
          primary_before_indirect_memory.primary_before == 1U &&
          primary_before_indirect_memory.child_after_wait == 0U &&
          primary_before_indirect_memory.primary_after == 0U,
          "repeated nested WAIT polling does not replay committed primary commands");
    primary_before_indirect_memory.poll_value = 0xA1B2C3D4U;
    check(primary_before_indirect_gpu.execute_stream_result(
              primary_before_indirect_submission,
              read_primary_before_indirect) ==
              XenosCommandProcessor::StreamResult::Completed &&
          primary_before_indirect_memory.primary_before == 1U &&
          primary_before_indirect_memory.child_after_wait == 1U &&
          primary_before_indirect_memory.primary_after == 1U,
          "nested indirect resume does not replay earlier primary side effects");

    // Cancelling a nested WAIT must release both the retained primary stream
    // and the now-idle root indirect staging allocation.
    primary_before_indirect_memory.poll_value = 0U;
    check(primary_before_indirect_gpu.execute_stream_result(
              primary_before_indirect_submission,
              read_primary_before_indirect) ==
              XenosCommandProcessor::StreamResult::Pending,
          "nested indirect submission can be suspended again before cancellation");
    const auto nested_cancel_reserved_before =
        primary_before_indirect_gpu.memory_usage().reserved_bytes;
    primary_before_indirect_gpu.cancel_pending_stream();
    const auto nested_cancel_reserved_after =
        primary_before_indirect_gpu.memory_usage().reserved_bytes;
    check(!primary_before_indirect_gpu.wait_pending() &&
          nested_cancel_reserved_before >= nested_cancel_reserved_after +
              primary_before_indirect_memory.child.size() *
                  sizeof(std::uint32_t),
          "cancelling nested WAIT releases retained indirect staging capacity");


    // A WAIT in a later top-level indirect buffer must resume at that IB.
    // The completed earlier root buffer must not dispatch its event twice.
    struct LaterRootIndirectWaitMemory {
        std::array<std::uint32_t, 4> first_child{
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x51000U, 0x1111U};
        std::array<std::uint32_t, 10> second_child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x53000U, 0xA0B0C0D0U, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x52000U, 0x2222U};
        std::uint32_t poll_value{0U};
        std::size_t first_writes{0U};
        std::size_t second_writes{0U};
        std::size_t first_child_dword_reads{0U};
        std::size_t second_child_dword_reads{0U};
    } later_root_indirect_wait_memory;
    auto later_root_indirect_wait_gpu_storage = std::make_unique<XenosCommandProcessor>();
    auto& later_root_indirect_wait_gpu = *later_root_indirect_wait_gpu_storage;
    later_root_indirect_wait_gpu.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t) noexcept {
            auto* memory =
                static_cast<LaterRootIndirectWaitMemory*>(context);
            if (address == 0x51000U) {
                ++memory->first_writes;
                return true;
            }
            if (address == 0x52000U) {
                ++memory->second_writes;
                return true;
            }
            return false;
        }, &later_root_indirect_wait_memory);
    const auto read_later_root_indirect_wait =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= 0x50000U &&
                address < 0x50000U +
                    later_root_indirect_wait_memory.first_child.size() * 4U) {
                value = later_root_indirect_wait_memory.first_child[
                    (address - 0x50000U) / 4U];
                ++later_root_indirect_wait_memory.first_child_dword_reads;
                return true;
            }
            if (address >= 0x51000U &&
                address < 0x51000U +
                    later_root_indirect_wait_memory.second_child.size() * 4U) {
                value = later_root_indirect_wait_memory.second_child[
                    (address - 0x51000U) / 4U];
                ++later_root_indirect_wait_memory.second_child_dword_reads;
                return true;
            }
            if (address == 0x53000U) {
                value = later_root_indirect_wait_memory.poll_value;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 6> later_root_indirect_wait_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x50000U, 4U,
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x51000U, 10U};
    check(later_root_indirect_wait_gpu.execute_stream_result(
              later_root_indirect_wait_submission,
              read_later_root_indirect_wait) ==
              XenosCommandProcessor::StreamResult::Pending &&
          later_root_indirect_wait_memory.first_writes == 1U &&
          later_root_indirect_wait_memory.second_writes == 0U &&
          later_root_indirect_wait_memory.first_child_dword_reads ==
              later_root_indirect_wait_memory.first_child.size() &&
          later_root_indirect_wait_memory.second_child_dword_reads ==
              later_root_indirect_wait_memory.second_child.size(),
          "later root indirect WAIT suspends after staging both root trees");
    // Repeated scheduler polling must leave the completed first root
    // untouched while the later root's WAIT remains blocked.
    check(later_root_indirect_wait_gpu.execute_stream_result(
              later_root_indirect_wait_submission,
              read_later_root_indirect_wait) ==
              XenosCommandProcessor::StreamResult::Pending &&
          later_root_indirect_wait_memory.first_writes == 1U &&
          later_root_indirect_wait_memory.second_writes == 0U &&
          later_root_indirect_wait_memory.first_child_dword_reads ==
              later_root_indirect_wait_memory.first_child.size() &&
          later_root_indirect_wait_memory.second_child_dword_reads ==
              later_root_indirect_wait_memory.second_child.size(),
          "repeated later-root WAIT polling reuses both staged child buffers");
    later_root_indirect_wait_memory.poll_value = 0xA0B0C0D0U;
    check(later_root_indirect_wait_gpu.execute_stream_result(
              later_root_indirect_wait_submission,
              read_later_root_indirect_wait) ==
              XenosCommandProcessor::StreamResult::Completed &&
          later_root_indirect_wait_memory.first_writes == 1U &&
          later_root_indirect_wait_memory.second_writes == 1U &&
          later_root_indirect_wait_memory.first_child_dword_reads ==
              later_root_indirect_wait_memory.first_child.size() &&
          later_root_indirect_wait_memory.second_child_dword_reads ==
              later_root_indirect_wait_memory.second_child.size(),
          "later root indirect WAIT resume reuses staged children and commits once");

    // Save/restore a nested indirect WAIT as a complete continuation.
    // Mutating both guest IB levels after suspension must not change the
    // already-preflighted command tree used by the restored processor.
    struct SnapshotIndirectWaitMemory {
        std::array<std::uint32_t, 3> root{
            (3U << 30U) | (1U << 16U) |
                (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
            0x71000U, 10U};
        std::array<std::uint32_t, 10> child{
            (3U << 30U) | (4U << 16U) |
                (XenosCommandProcessor::native_pm4_wait_reg_mem_opcode << 8U),
            0x13U, 0x4500U, 0xA1B2C3D4U, 0xFFFFFFFFU, 0U,
            (3U << 30U) | (2U << 16U) |
                (XenosCommandProcessor::native_pm4_event_write_shd_opcode << 8U),
            0U, 0x4400U, 0x2222U};
        std::uint32_t poll_value{0U};
        std::size_t root_reads{0U};
        std::size_t child_reads{0U};
        std::uint32_t write_address{0U};
        std::uint32_t write_value{0U};
        std::size_t writes{0U};
    } snapshot_indirect_memory;
    const auto read_snapshot_indirect =
        [&](std::uint64_t address, std::uint32_t& value) noexcept {
            if (address >= 0x70000U &&
                address < 0x70000U + snapshot_indirect_memory.root.size() * 4U) {
                value = snapshot_indirect_memory.root[
                    (address - 0x70000U) / 4U];
                ++snapshot_indirect_memory.root_reads;
                return true;
            }
            if (address >= 0x71000U &&
                address < 0x71000U + snapshot_indirect_memory.child.size() * 4U) {
                value = snapshot_indirect_memory.child[
                    (address - 0x71000U) / 4U];
                ++snapshot_indirect_memory.child_reads;
                return true;
            }
            if (address == 0x4500U) {
                value = snapshot_indirect_memory.poll_value;
                return true;
            }
            return false;
        };
    const std::array<std::uint32_t, 3> snapshot_indirect_submission{
        (3U << 30U) | (1U << 16U) |
            (XenosCommandProcessor::native_pm4_indirect_buffer_opcode << 8U),
        0x70000U, 3U};
    auto snapshot_indirect_source_storage = std::make_unique<XenosCommandProcessor>();
    auto& snapshot_indirect_source = *snapshot_indirect_source_storage;
    check(snapshot_indirect_source.execute_stream_result(
              snapshot_indirect_submission, read_snapshot_indirect) ==
              XenosCommandProcessor::StreamResult::Pending &&
          snapshot_indirect_source.wait_pending(),
          "nested indirect WAIT retains a resumable command tree before snapshot");
    XenosCommandProcessor::Snapshot suspended_indirect_snapshot;
    check(snapshot_indirect_source.capture_snapshot(suspended_indirect_snapshot) &&
          suspended_indirect_snapshot.pending_stream ==
              std::vector<std::uint32_t>(snapshot_indirect_submission.begin(),
                                         snapshot_indirect_submission.end()) &&
          suspended_indirect_snapshot.pending_indirect_resume &&
          suspended_indirect_snapshot.pending_indirect_root.size() == 3U &&
          suspended_indirect_snapshot.pending_indirect_descendants.size() == 1U &&
          suspended_indirect_snapshot.pending_indirect_descendants[0].size() == 10U,
          "GPU snapshot includes primary stream and cached root IB words");
    const auto snapshot_root_reads = snapshot_indirect_memory.root_reads;
    const auto snapshot_child_reads = snapshot_indirect_memory.child_reads;
    snapshot_indirect_memory.root[1] = 0x72000U;
    snapshot_indirect_memory.root[2] = 4U;
    snapshot_indirect_memory.child[8] = 0x7300U;
    snapshot_indirect_memory.child[9] = 0xDEADBEEFU;
    auto snapshot_indirect_restored_storage = std::make_unique<XenosCommandProcessor>();
    auto& snapshot_indirect_restored = *snapshot_indirect_restored_storage;
    snapshot_indirect_restored.set_physical_writeback(
        [](void* context, std::uint32_t address,
           std::uint32_t value) noexcept {
            auto* memory = static_cast<SnapshotIndirectWaitMemory*>(context);
            memory->write_address = address;
            memory->write_value = value;
            ++memory->writes;
            return true;
        }, &snapshot_indirect_memory);
    check(snapshot_indirect_restored.restore_snapshot(suspended_indirect_snapshot) &&
          snapshot_indirect_restored.wait_pending(),
          "restores suspended indirect command continuation into another GPU");
    snapshot_indirect_memory.poll_value = 0xA1B2C3D4U;
    check(snapshot_indirect_restored.execute_stream_result(
              snapshot_indirect_submission, read_snapshot_indirect) ==
              XenosCommandProcessor::StreamResult::Completed &&
          snapshot_indirect_memory.writes == 1U &&
          snapshot_indirect_memory.write_address == 0x4400U &&
          snapshot_indirect_memory.write_value == 0x2222U &&
          snapshot_indirect_memory.root_reads == snapshot_root_reads &&
          snapshot_indirect_memory.child_reads == snapshot_child_reads,
          "restored nested indirect WAIT resumes from cached root words without guest RAM rereads");

    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
