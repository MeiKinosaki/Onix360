#pragma once
#include <algorithm>
#include "onix360/cpu/xenon_state.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/memory/powerpc_hashed_page_table.hpp"
#include "onix360/machine/xenon_core.hpp"
#include "onix360/state/shader_state_codec.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <vector>
#include <utility>
#include <optional>
#include <map>
#include <cmath>
#include <cstring>

namespace onix360::state {
struct Snapshot {
 cpu::XenonThreadState cpu;
 std::vector<std::uint8_t> ram;
 std::vector<std::uint8_t> page_permissions;
 memory::AddressSpace::Snapshot address_space;
 memory::PowerPcHashedPageTable::Snapshot hashed_page_table;
 bool mmu_enabled{false};
 bool hashed_mmu_enabled{false};
 bool execution_paused{false};
 std::optional<kernel::KernelRuntime::Snapshot> kernel;
 // Persistent subset: Xenos registers and software framebuffer only.
 std::vector<std::uint32_t> gpu_registers;
 gpu::XenosFramebuffer::Snapshot gpu_framebuffer;
 gpu::XenosCommandProcessor::DrawSubmission gpu_last_draw;
 gpu::XenosVertexPipeline::Layout gpu_vertex_layout{};
 bool gpu_vertex_layout_valid{false};
 std::uint64_t gpu_draw_count{0},gpu_event_write_completion_count{0};
 bool gpu_blend_state_supported{true};
 std::array<bool,1024> gpu_alu_constant_written{};
 std::array<bool,8> gpu_bool_constant_written{};
 bool gpu_interrupt_enabled{false},gpu_interrupt_pending{false};
 // Persisted shader IR and execution state. Host texture pointers are
 // represented only by stable binding-presence bits in the v11 wire schema.
 std::vector<gpu::XenosShaderProgram::Instruction> gpu_fragment_program,gpu_fragment_alu_program;
 std::vector<gpu::XenosShaderProgram::FlowInstruction> gpu_fragment_flow_program;
 gpu::XenosShaderProgram::State gpu_fragment_state{};
 std::array<bool,16> gpu_fragment_texture_bound{};
 bool gpu_fragment_program_enabled{false},gpu_fragment_control_flow_enabled{false};
 std::vector<gpu::XenosShaderProgram::Instruction> gpu_vertex_program,gpu_vertex_alu_program;
 std::vector<gpu::XenosShaderProgram::FlowInstruction> gpu_vertex_flow_program;
 gpu::XenosShaderProgram::State gpu_vertex_state{};
 std::array<bool,16> gpu_vertex_texture_bound{};
 std::array<std::uint8_t,6> gpu_vertex_register_mapping{};
 bool gpu_vertex_program_enabled{false},gpu_vertex_control_flow_enabled{false};
};
class StateFile {
public:
 static constexpr std::uint32_t kVersion=11;
 static constexpr std::uint32_t kMaxAddressMappings=1U<<20U;
 static constexpr std::uint64_t kMaxRamBytes=512ULL*1024ULL*1024ULL;
 static bool save(const std::string& path,const Snapshot& snapshot,std::string* error=nullptr) {
  if(snapshot.ram.size()>kMaxRamBytes)return fail(error,"RAM snapshot exceeds safety limit");
  const std::size_t page_count=(snapshot.ram.size()+memory::PhysicalMemory::page_size-1U)/memory::PhysicalMemory::page_size;
  if(!snapshot.page_permissions.empty()&&snapshot.page_permissions.size()!=page_count)return fail(error,"RAM page-permission count does not match RAM size");
  for(const auto permission:snapshot.page_permissions)if((permission&0xF8U)!=0U)return fail(error,"invalid RAM page permissions");
  std::vector<std::uint8_t> payload;
  payload.reserve(kCpuV3Bytes+snapshot.ram.size()+page_count);
  for(auto v:snapshot.cpu.gpr)put64(payload,v);
  for(auto v:snapshot.cpu.fpr)put64(payload,v);
  for(const auto& reg:snapshot.cpu.vr)for(auto lane:reg.lane)put32(payload,lane);
  put64(payload,snapshot.cpu.pc);put64(payload,snapshot.cpu.lr);
  put64(payload,snapshot.cpu.ctr);put64(payload,snapshot.cpu.xer);
  put64(payload,snapshot.cpu.msr);put64(payload,snapshot.cpu.srr0);
  put64(payload,snapshot.cpu.srr1);put64(payload,snapshot.cpu.dar);
  put64(payload,snapshot.cpu.reservation_address);
  put64(payload,snapshot.cpu.timebase_ticks);
  put32(payload,snapshot.cpu.cr);put32(payload,snapshot.cpu.fpscr);put32(payload,snapshot.cpu.vscr);
  for(auto v:snapshot.cpu.segment_registers)put32(payload,v);
  put32(payload,snapshot.cpu.decrementer);put32(payload,snapshot.cpu.exception_vector);
  put8(payload,snapshot.cpu.exception_pending);
  put8(payload,snapshot.cpu.external_interrupt_pending);
  put8(payload,snapshot.cpu.decrementer_interrupt_pending);
  put8(payload,snapshot.cpu.reservation_valid);
  payload.insert(payload.end(),snapshot.ram.begin(),snapshot.ram.end());
  for(std::size_t page=0;page<page_count;++page)payload.push_back(snapshot.page_permissions.empty()?0x07U:snapshot.page_permissions[page]);
  if(snapshot.address_space.pages.size()>kMaxAddressMappings)return fail(error,"too many address-space mappings");
  for(std::size_t i=0;i<snapshot.address_space.pages.size();++i){
   const auto& page=snapshot.address_space.pages[i];
   if((page.virtual_address&(memory::AddressSpace::page_size-1U))!=0U||(page.physical_address&(memory::AddressSpace::page_size-1U))!=0U||(page.permissions&7U)==0U||(page.permissions&~7U)!=0U)return fail(error,"invalid address-space page mapping");
   for(std::size_t j=0;j<i;++j)if(snapshot.address_space.pages[j].virtual_address==page.virtual_address)return fail(error,"duplicate address-space virtual page");
  }
  for(const auto& bat:snapshot.address_space.bats)if(bat.valid&&(bat.size<memory::AddressSpace::minimum_bat_size||bat.size>memory::AddressSpace::maximum_bat_size||(bat.size&(bat.size-1U))!=0U||(bat.virtual_base&(bat.size-1U))!=0U||(bat.physical_base&(bat.size-1U))!=0U||(bat.permissions&7U)==0U||(bat.permissions&~7U)!=0U))return fail(error,"invalid address-space BAT mapping");
  const auto& hpt=snapshot.hashed_page_table;
  if(hpt.configured){
   if(hpt.group_count<memory::PowerPcHashedPageTable::minimum_group_count||hpt.group_count>memory::PowerPcHashedPageTable::maximum_group_count||(hpt.group_count&(hpt.group_count-1U))!=0U)return fail(error,"invalid hashed page table group count");
   const std::uint64_t table_bytes=hpt.group_count*memory::PowerPcHashedPageTable::entries_per_group*memory::PowerPcHashedPageTable::pte_size;
   if((hpt.physical_base%table_bytes)!=0U||hpt.physical_base>snapshot.ram.size()||table_bytes>snapshot.ram.size()-hpt.physical_base)return fail(error,"hashed page table is outside guest RAM");
  }
  put32(payload,static_cast<std::uint32_t>(snapshot.address_space.pages.size()));
  for(const auto& page:snapshot.address_space.pages){put64(payload,page.virtual_address);put64(payload,page.physical_address);put8(payload,page.permissions);}
  for(const auto& bat:snapshot.address_space.bats){put64(payload,bat.virtual_base);put64(payload,bat.physical_base);put64(payload,bat.size);put8(payload,bat.permissions);put8(payload,bat.valid);}
  put32(payload,hpt.physical_base);put64(payload,hpt.group_count);put8(payload,hpt.configured);
  put8(payload,snapshot.mmu_enabled);put8(payload,snapshot.hashed_mmu_enabled);put8(payload,snapshot.execution_paused);
  put8(payload,snapshot.kernel.has_value());
  if(snapshot.kernel){
   const auto& k=*snapshot.kernel;
   kernel::KernelRuntime kernel_validator;if(!kernel_validator.restore_snapshot(k))return fail(error,"invalid kernel runtime snapshot");
   const auto& sch=k.threads;
   if(sch.capacity>65536U||sch.threads.size()>sch.capacity||sch.ready_order.size()>sch.threads.size()||sch.timed_waiters.size()>sch.threads.size()||k.synchronization.events.size()>65536U||k.synchronization.semaphores.size()>65536U)return fail(error,"kernel snapshot exceeds safety limits");
   put64(payload,sch.capacity);put32(payload,sch.next_id);put32(payload,static_cast<std::uint32_t>(sch.threads.size()));
   for(const auto& t:sch.threads){put32(payload,t.id);put8(payload,t.priority);put8(payload,static_cast<std::uint8_t>(t.status));put_thread_state(payload,t.context);}
   put32(payload,static_cast<std::uint32_t>(sch.ready_order.size()));for(auto id:sch.ready_order)put32(payload,id);
   put8(payload,sch.current.has_value());if(sch.current)put32(payload,*sch.current);
    put32(payload,static_cast<std::uint32_t>(sch.timed_waiters.size()));
    for(const auto& [deadline,id]:sch.timed_waiters){put64(payload,deadline);put32(payload,id);}
    put64(payload,sch.virtual_time_100ns);put64(payload,sch.cycle_remainder);
   const auto& sync=k.synchronization;put32(payload,sync.next_id);
   put32(payload,static_cast<std::uint32_t>(sync.events.size()));
   for(const auto& e:sync.events){if(e.waiters.size()+e.granted_waiters.size()>sch.threads.size())return fail(error,"too many event waiters");put32(payload,e.id);put8(payload,e.manual_reset);put8(payload,e.signaled);put32(payload,static_cast<std::uint32_t>(e.waiters.size()));for(auto id:e.waiters)put32(payload,id);put32(payload,static_cast<std::uint32_t>(e.granted_waiters.size()));for(auto id:e.granted_waiters)put32(payload,id);}
   put32(payload,static_cast<std::uint32_t>(sync.semaphores.size()));
   for(const auto& sem:sync.semaphores){if(sem.waiters.size()+sem.granted_waiters.size()>sch.threads.size())return fail(error,"too many semaphore waiters");put32(payload,sem.id);put32(payload,sem.count);put32(payload,sem.maximum_count);put32(payload,static_cast<std::uint32_t>(sem.waiters.size()));for(auto id:sem.waiters)put32(payload,id);put32(payload,static_cast<std::uint32_t>(sem.granted_waiters.size()));for(auto id:sem.granted_waiters)put32(payload,id);}
  }
  if(!snapshot.gpu_registers.empty()){
   if(snapshot.gpu_registers.size()>65536U)return fail(error,"GPU register image exceeds safety limit");
   if(!gpu::XenosFramebuffer::valid_snapshot(snapshot.gpu_framebuffer))return fail(error,"invalid GPU framebuffer snapshot");
   put32(payload,static_cast<std::uint32_t>(snapshot.gpu_registers.size()));
   for(auto value:snapshot.gpu_registers)put32(payload,value);
   const auto& fb=snapshot.gpu_framebuffer;
   put32(payload,fb.width);put32(payload,fb.height);put64(payload,fb.present_count);put64(payload,fb.generation);put8(payload,fb.alpha_blend_enabled);
   const auto put_pixels=[&](const std::vector<std::uint32_t>& values){put32(payload,static_cast<std::uint32_t>(values.size()));for(auto value:values)put32(payload,value);};
   put_pixels(fb.pixels);put_pixels(fb.front_buffer);
   put32(payload,static_cast<std::uint32_t>(fb.depth_buffer.size()));
   for(float value:fb.depth_buffer){if(!std::isfinite(value)||value<0.0F||value>1.0F)return fail(error,"invalid GPU depth-buffer value");std::uint32_t bits=0;std::memcpy(&bits,&value,sizeof(bits));put32(payload,bits);}
  }else{
   if(!snapshot.gpu_framebuffer.pixels.empty()||snapshot.gpu_framebuffer.width!=0U||snapshot.gpu_framebuffer.height!=0U)return fail(error,"GPU framebuffer cannot be saved without a register image");
   put32(payload,0U);
  }
  const auto& draw=snapshot.gpu_last_draw;
  if(draw.index_count>65535U||(draw.indices_available&&draw.indices.size()!=draw.index_count)||(draw.triangles_available&&draw.triangle_indices.size()%3U!=0U)||
     draw.indices.size()>65535U||draw.triangle_indices.size()>196605U||draw.line_indices.size()>131070U||draw.point_indices.size()>65535U||draw.adjacency_indices.size()>65535U)
   return fail(error,"invalid GPU draw submission snapshot");
  if(snapshot.gpu_vertex_layout_valid&&!gpu::XenosVertexPipeline::valid(snapshot.gpu_vertex_layout))return fail(error,"invalid GPU vertex layout snapshot");
  put32(payload,draw.primitive_type);put32(payload,draw.source_select);put32(payload,draw.major_mode);put32(payload,draw.index_format);
  put32(payload,draw.index_count);put32(payload,draw.index_address);put32(payload,draw.index_byte_length);put32(payload,draw.endian_mode);
  put8(payload,draw.indexed);put8(payload,draw.indices_available);put8(payload,draw.triangles_available);put8(payload,draw.lines_available);put8(payload,draw.points_available);put8(payload,draw.adjacency_available);
  const auto put_index_vector=[&](const std::vector<std::uint32_t>& values,std::size_t limit){if(values.size()>limit)return false;put32(payload,static_cast<std::uint32_t>(values.size()));for(auto value:values)put32(payload,value);return true;};
  if(!put_index_vector(draw.indices,65535U)||!put_index_vector(draw.triangle_indices,196605U)||!put_index_vector(draw.line_indices,131070U)||!put_index_vector(draw.point_indices,65535U)||!put_index_vector(draw.adjacency_indices,65535U))return fail(error,"GPU draw index data exceeds safety limit");
  const auto& layout=snapshot.gpu_vertex_layout;
  for(const auto& stream:layout.streams){put32(payload,stream.guest_address);put32(payload,stream.stride);put32(payload,stream.vertex_count);put32(payload,stream.endian);}
  for(const auto& element:layout.elements){put32(payload,element.stream);put32(payload,element.offset);put8(payload,static_cast<std::uint8_t>(element.format));}
  put8(payload,layout.element_count);put8(payload,layout.position_element);put8(payload,layout.color_element);put8(payload,layout.texcoord_element);
  const auto put_float=[&](float value){std::uint32_t bits=0;std::memcpy(&bits,&value,sizeof(bits));put32(payload,bits);};
  for(float value:layout.position_matrix)put_float(value);
  put32(payload,layout.viewport_x);put32(payload,layout.viewport_y);put32(payload,layout.viewport_width);put32(payload,layout.viewport_height);put_float(layout.depth_min);put_float(layout.depth_max);
  put8(payload,snapshot.gpu_vertex_layout_valid);put64(payload,snapshot.gpu_draw_count);put64(payload,snapshot.gpu_event_write_completion_count);put8(payload,snapshot.gpu_blend_state_supported);
  for(bool value:snapshot.gpu_alu_constant_written)put8(payload,value);for(bool value:snapshot.gpu_bool_constant_written)put8(payload,value);
  put8(payload,snapshot.gpu_interrupt_enabled);put8(payload,snapshot.gpu_interrupt_pending);
  if(!encode_shader_set(payload,snapshot.gpu_fragment_program,snapshot.gpu_fragment_flow_program,snapshot.gpu_fragment_alu_program,snapshot.gpu_fragment_state,snapshot.gpu_fragment_texture_bound,snapshot.gpu_fragment_program_enabled,snapshot.gpu_fragment_control_flow_enabled)||
     !encode_shader_set(payload,snapshot.gpu_vertex_program,snapshot.gpu_vertex_flow_program,snapshot.gpu_vertex_alu_program,snapshot.gpu_vertex_state,snapshot.gpu_vertex_texture_bound,snapshot.gpu_vertex_program_enabled,snapshot.gpu_vertex_control_flow_enabled))
   return fail(error,"shader program exceeds save-state safety limits");
  if(!valid_vertex_register_mapping(snapshot.gpu_vertex_register_mapping))
   return fail(error,"invalid GPU vertex shader register mapping");
  for(auto value:snapshot.gpu_vertex_register_mapping)put8(payload,value);
  std::ofstream out(path,std::ios::binary|std::ios::trunc);
  if(!out)return fail(error,"cannot create save-state file");
  out.write("Onix360ST\0",8); write32(out,kVersion);write64(out,snapshot.ram.size());write64(out,payload.size());
  write64(out,checksum(payload));
  out.write(reinterpret_cast<const char*>(payload.data()),static_cast<std::streamsize>(payload.size()));
  if(!out)return fail(error,"failed while writing save-state data");
  if(error)error->clear();return true;
 }
 static bool load(const std::string& path,Snapshot& destination,std::string* error=nullptr) {
  std::ifstream in(path,std::ios::binary);if(!in)return fail(error,"cannot open save-state file");
  char magic[8]{};in.read(magic,8);if(!in||std::string(magic,8)!=std::string("Onix360ST\0",8))return fail(error,"invalid save-state signature");
  std::uint32_t version=0;std::uint64_t ram_size=0,payload_size=0,expected=0;
  if(!read32(in,version)||!read64(in,ram_size)||!read64(in,payload_size)||!read64(in,expected))return fail(error,"truncated save-state header");
  if(version<1U||version>kVersion)return fail(error,"unsupported save-state version");
  const std::uint64_t cpu_bytes=version==1U?kCpuV1Bytes:(version>=6U?kCpuV3Bytes:kCpuV2Bytes);
  if(ram_size>kMaxRamBytes)return fail(error,"RAM snapshot exceeds safety limit");
  const std::uint64_t page_count=(ram_size+memory::PhysicalMemory::page_size-1U)/memory::PhysicalMemory::page_size;
  const std::uint64_t legacy_size=cpu_bytes+ram_size+(version>=3U?page_count:0U);
  const std::uint64_t max_v4_size=legacy_size+4ULL+static_cast<std::uint64_t>(kMaxAddressMappings)*17ULL+8ULL*26ULL+4ULL+8ULL+4ULL;
  const std::uint64_t max_v5_size=max_v4_size+256ULL*1024ULL*1024ULL;
  const std::uint64_t max_v6_size=max_v5_size+4ULL+65536ULL*4ULL;
  const std::uint64_t max_v7_size=max_v6_size+2ULL*65536ULL*4ULL;
  const std::uint64_t max_v8_size=max_v7_size+4ULL+65536ULL*12ULL+16ULL;
  const std::uint64_t max_v9_size=max_v8_size+65536ULL*4ULL+25ULL+3ULL*2073600ULL*4ULL+12ULL;
  const std::uint64_t max_v10_size=max_v9_size+128ULL*1024ULL*1024ULL;
  const std::uint64_t max_v11_shader_size=2ULL*(14ULL+2ULL*ShaderStateCodec::kMaxProgramInstructions*37ULL+ShaderStateCodec::kMaxProgramInstructions*14ULL+6707ULL)+6ULL;
  const std::uint64_t max_v11_size=max_v10_size+max_v11_shader_size;
  if((version>=11U&&payload_size>max_v11_size)||(version==10U&&payload_size>max_v10_size)||(version==9U&&payload_size>max_v9_size)||(version==8U&&payload_size>max_v8_size)||(version<4U&&payload_size!=legacy_size)||(version==4U&&(payload_size<legacy_size+4ULL+8ULL*26ULL+4ULL+8ULL+4ULL||payload_size>max_v4_size))||(version==5U&&(payload_size<legacy_size+4ULL+8ULL*26ULL+4ULL+8ULL+5ULL||payload_size>max_v5_size))||(version==6U&&(payload_size<legacy_size+4ULL+8ULL*26ULL+4ULL+8ULL+5ULL||payload_size>max_v6_size))||(version==7U&&(payload_size<legacy_size+4ULL+8ULL*26ULL+4ULL+8ULL+5ULL||payload_size>max_v7_size)))return fail(error,"invalid save-state payload size");
  std::vector<std::uint8_t> payload(static_cast<std::size_t>(payload_size));
  in.read(reinterpret_cast<char*>(payload.data()),static_cast<std::streamsize>(payload.size()));
  if(in.gcount()!=static_cast<std::streamsize>(payload.size()))return fail(error,"truncated save-state payload");
  char extra;if(in.get(extra))return fail(error,"unexpected trailing data in save-state");
  if(checksum(payload)!=expected)return fail(error,"save-state checksum mismatch");
  Snapshot candidate;std::size_t p=0;
  for(auto& v:candidate.cpu.gpr)v=get64(payload,p);
  if(version==1U) {
   candidate.cpu.pc=get64(payload,p);candidate.cpu.lr=get64(payload,p);
   candidate.cpu.ctr=get64(payload,p);candidate.cpu.xer=get64(payload,p);
   candidate.cpu.cr=get32(payload,p);candidate.cpu.msr=get64(payload,p);
   candidate.cpu.fpscr=get32(payload,p);
  } else {
   for(auto& v:candidate.cpu.fpr)v=get64(payload,p);
   for(auto& reg:candidate.cpu.vr)for(auto& lane:reg.lane)lane=get32(payload,p);
   candidate.cpu.pc=get64(payload,p);candidate.cpu.lr=get64(payload,p);
   candidate.cpu.ctr=get64(payload,p);candidate.cpu.xer=get64(payload,p);
   candidate.cpu.msr=get64(payload,p);candidate.cpu.srr0=get64(payload,p);
   candidate.cpu.srr1=get64(payload,p);candidate.cpu.dar=get64(payload,p);
   candidate.cpu.reservation_address=get64(payload,p);
   candidate.cpu.timebase_ticks=get64(payload,p);
   candidate.cpu.cr=get32(payload,p);candidate.cpu.fpscr=get32(payload,p);if(version>=6U)candidate.cpu.vscr=get32(payload,p);
   for(auto& v:candidate.cpu.segment_registers)v=get32(payload,p);
   candidate.cpu.decrementer=get32(payload,p);
   candidate.cpu.exception_vector=get32(payload,p);
   candidate.cpu.exception_pending=get8(payload,p)!=0;
   candidate.cpu.external_interrupt_pending=get8(payload,p)!=0;
   candidate.cpu.decrementer_interrupt_pending=get8(payload,p)!=0;
   candidate.cpu.reservation_valid=get8(payload,p)!=0;
  }
  candidate.ram.assign(payload.begin()+static_cast<std::ptrdiff_t>(p),payload.begin()+static_cast<std::ptrdiff_t>(p+ram_size));
  p+=static_cast<std::size_t>(ram_size);
  if(version>=3U){candidate.page_permissions.assign(payload.begin()+static_cast<std::ptrdiff_t>(p),payload.begin()+static_cast<std::ptrdiff_t>(p+page_count));for(const auto permission:candidate.page_permissions)if((permission&0xF8U)!=0U)return fail(error,"invalid RAM page permissions");p+=static_cast<std::size_t>(page_count);}
  else candidate.page_permissions.assign(static_cast<std::size_t>(page_count),0x07U);
  if(version>=4U){
   if(p+4U>payload.size())return fail(error,"truncated address-space mapping count");
   const auto mapping_count=get32(payload,p);
   if(mapping_count>kMaxAddressMappings||static_cast<std::uint64_t>(mapping_count)*17ULL>payload.size()-p)return fail(error,"invalid address-space mapping count");
   candidate.address_space.pages.reserve(mapping_count);
   for(std::uint32_t i=0;i<mapping_count;++i){
    memory::AddressSpace::PageMapping page{get64(payload,p),get64(payload,p),get8(payload,p)};
    if((page.virtual_address&(memory::AddressSpace::page_size-1U))!=0U||(page.physical_address&(memory::AddressSpace::page_size-1U))!=0U||(page.permissions&7U)==0U||(page.permissions&~7U)!=0U)return fail(error,"invalid address-space page mapping");
    for(const auto& prior:candidate.address_space.pages)if(prior.virtual_address==page.virtual_address)return fail(error,"duplicate address-space virtual page");
    candidate.address_space.pages.push_back(page);
   }
   for(auto& bat:candidate.address_space.bats){
    if(p+26U>payload.size())return fail(error,"truncated BAT snapshot");
    bat.virtual_base=get64(payload,p);bat.physical_base=get64(payload,p);bat.size=get64(payload,p);bat.permissions=get8(payload,p);bat.valid=get8(payload,p)!=0U;
    if(bat.valid&&(bat.size<memory::AddressSpace::minimum_bat_size||bat.size>memory::AddressSpace::maximum_bat_size||(bat.size&(bat.size-1U))!=0U||(bat.virtual_base&(bat.size-1U))!=0U||(bat.physical_base&(bat.size-1U))!=0U||(bat.permissions&7U)==0U||(bat.permissions&~7U)!=0U))return fail(error,"invalid BAT snapshot");
   }
   if(p+16U>payload.size())return fail(error,"truncated hashed page table snapshot");
   candidate.hashed_page_table.physical_base=get32(payload,p);candidate.hashed_page_table.group_count=static_cast<std::size_t>(get64(payload,p));candidate.hashed_page_table.configured=get8(payload,p)!=0U;
   candidate.mmu_enabled=get8(payload,p)!=0U;candidate.hashed_mmu_enabled=get8(payload,p)!=0U;candidate.execution_paused=get8(payload,p)!=0U;
   if(candidate.hashed_page_table.configured){
    const auto groups=candidate.hashed_page_table.group_count;
    if(groups<memory::PowerPcHashedPageTable::minimum_group_count||groups>memory::PowerPcHashedPageTable::maximum_group_count||(groups&(groups-1U))!=0U)return fail(error,"invalid hashed page table group count");
    const std::uint64_t table_bytes=groups*memory::PowerPcHashedPageTable::entries_per_group*memory::PowerPcHashedPageTable::pte_size;
    if((candidate.hashed_page_table.physical_base%table_bytes)!=0U||candidate.hashed_page_table.physical_base>candidate.ram.size()||table_bytes>candidate.ram.size()-candidate.hashed_page_table.physical_base)return fail(error,"hashed page table is outside guest RAM");
   }
   if(candidate.hashed_mmu_enabled&&!candidate.hashed_page_table.configured)return fail(error,"hashed MMU enabled without a configured page table");
  }
  if(version>=5U){
   if(p>=payload.size())return fail(error,"truncated kernel snapshot flag");
   const bool has_kernel=get8(payload,p)!=0U;
   if(has_kernel){
    kernel::KernelRuntime::Snapshot k;auto& sch=k.threads;
    if(p+16U>payload.size())return fail(error,"truncated scheduler snapshot");
    const auto capacity=get64(payload,p);if(capacity>65536U)return fail(error,"scheduler capacity exceeds limit");sch.capacity=static_cast<std::size_t>(capacity);sch.next_id=get32(payload,p);
    const auto count=get32(payload,p);if(count>sch.capacity||static_cast<std::uint64_t>(count)*8ULL>payload.size()-p)return fail(error,"invalid scheduler thread count");
    sch.threads.reserve(count);for(std::uint32_t i=0;i<count;++i){if(p+6U>payload.size())return fail(error,"truncated scheduler thread");kernel::KernelThread t;t.id=get32(payload,p);t.priority=get8(payload,p);t.status=static_cast<kernel::ThreadStatus>(get8(payload,p));if(!get_thread_state(payload,p,t.context,version>=6U))return fail(error,"truncated guest thread context");sch.threads.push_back(std::move(t));}
    if(p+4U>payload.size())return fail(error,"truncated ready queue");const auto ready=get32(payload,p);if(ready>count||static_cast<std::uint64_t>(ready)*4ULL>payload.size()-p)return fail(error,"invalid ready queue size");for(std::uint32_t i=0;i<ready;++i)sch.ready_order.push_back(get32(payload,p));
    if(p>=payload.size())return fail(error,"truncated current thread flag");if(get8(payload,p)){if(p+4U>payload.size())return fail(error,"truncated current thread");sch.current=get32(payload,p);}
     if(version>=8U){if(p+4U>payload.size())return fail(error,"truncated timed-wait count");const auto timers=get32(payload,p);if(timers>count||static_cast<std::uint64_t>(timers)*12ULL>payload.size()-p)return fail(error,"invalid timed-wait count");for(std::uint32_t i=0;i<timers;++i){const auto deadline=get64(payload,p);const auto id=get32(payload,p);sch.timed_waiters.emplace_back(deadline,id);}if(p+16U>payload.size())return fail(error,"truncated virtual clock");sch.virtual_time_100ns=get64(payload,p);sch.cycle_remainder=get64(payload,p);}
    if(p+8U>payload.size())return fail(error,"truncated synchronization snapshot");auto& sync=k.synchronization;sync.next_id=get32(payload,p);
    const auto events=get32(payload,p);if(events>65536U)return fail(error,"too many kernel events");
    for(std::uint32_t i=0;i<events;++i){if(p+10U>payload.size())return fail(error,"truncated event");kernel::KernelSynchronization::EventSnapshot e;e.id=get32(payload,p);e.manual_reset=get8(payload,p)!=0;e.signaled=get8(payload,p)!=0;const auto waiters=get32(payload,p);if(waiters>count||static_cast<std::uint64_t>(waiters)*4ULL>payload.size()-p)return fail(error,"invalid event waiter count");for(std::uint32_t n=0;n<waiters;++n)e.waiters.push_back(get32(payload,p));if(version>=7U){if(p+4U>payload.size())return fail(error,"truncated event granted-waiter count");const auto granted=get32(payload,p);if(granted>count-waiters||static_cast<std::uint64_t>(granted)*4ULL>payload.size()-p)return fail(error,"invalid event granted-waiter count");for(std::uint32_t n=0;n<granted;++n)e.granted_waiters.push_back(get32(payload,p));}sync.events.push_back(std::move(e));}
    if(p+4U>payload.size())return fail(error,"truncated semaphore count");const auto semaphores=get32(payload,p);if(semaphores>65536U)return fail(error,"too many kernel semaphores");
    for(std::uint32_t i=0;i<semaphores;++i){if(p+16U>payload.size())return fail(error,"truncated semaphore");kernel::KernelSynchronization::SemaphoreSnapshot sem;sem.id=get32(payload,p);sem.count=get32(payload,p);sem.maximum_count=get32(payload,p);const auto waiters=get32(payload,p);if(waiters>count||static_cast<std::uint64_t>(waiters)*4ULL>payload.size()-p)return fail(error,"invalid semaphore waiter count");for(std::uint32_t n=0;n<waiters;++n)sem.waiters.push_back(get32(payload,p));if(version>=7U){if(p+4U>payload.size())return fail(error,"truncated semaphore granted-waiter count");const auto granted=get32(payload,p);if(granted>count-waiters||static_cast<std::uint64_t>(granted)*4ULL>payload.size()-p)return fail(error,"invalid semaphore granted-waiter count");for(std::uint32_t n=0;n<granted;++n)sem.granted_waiters.push_back(get32(payload,p));}sync.semaphores.push_back(std::move(sem));}
    kernel::KernelRuntime validator;if(!validator.restore_snapshot(k))return fail(error,"invalid kernel runtime snapshot");candidate.kernel=std::move(k);
   }
  }
  if(version>=9U){
   if(p+4U>payload.size())return fail(error,"truncated GPU register count");
   const auto count=get32(payload,p);
   if(count>65536U||static_cast<std::uint64_t>(count)*4ULL>payload.size()-p)return fail(error,"invalid GPU register count");
   candidate.gpu_registers.reserve(count);for(std::uint32_t i=0;i<count;++i)candidate.gpu_registers.push_back(get32(payload,p));
   if(count!=0U){
    if(p+25U>payload.size())return fail(error,"truncated GPU framebuffer header");
    auto& fb=candidate.gpu_framebuffer;fb.width=get32(payload,p);fb.height=get32(payload,p);fb.present_count=get64(payload,p);fb.generation=get64(payload,p);fb.alpha_blend_enabled=get8(payload,p)!=0U;
    const auto expected=static_cast<std::uint64_t>(fb.width)*fb.height;
    if(fb.width>1920U||fb.height>1080U||((fb.width==0U)!=(fb.height==0U))||expected>2073600ULL)return fail(error,"invalid GPU framebuffer dimensions");
    const auto read_pixels=[&](std::vector<std::uint32_t>& values)->bool{if(p+4U>payload.size())return false;const auto n=get32(payload,p);if(n>2073600U||static_cast<std::uint64_t>(n)*4ULL>payload.size()-p)return false;values.reserve(n);for(std::uint32_t i=0;i<n;++i)values.push_back(get32(payload,p));return true;};
    if(!read_pixels(fb.pixels)||!read_pixels(fb.front_buffer))return fail(error,"invalid GPU framebuffer pixel count");
    if(p+4U>payload.size())return fail(error,"truncated GPU depth-buffer count");const auto depths=get32(payload,p);
    if(depths>2073600U||static_cast<std::uint64_t>(depths)*4ULL>payload.size()-p)return fail(error,"invalid GPU depth-buffer count");
    fb.depth_buffer.reserve(depths);for(std::uint32_t i=0;i<depths;++i){const auto bits=get32(payload,p);float value=0.0F;std::memcpy(&value,&bits,sizeof(value));if(!std::isfinite(value)||value<0.0F||value>1.0F)return fail(error,"invalid GPU depth-buffer value");fb.depth_buffer.push_back(value);}
    if(!gpu::XenosFramebuffer::valid_snapshot(fb))return fail(error,"invalid GPU framebuffer snapshot");
   }
  }
  if(version>=10U){
   auto& draw=candidate.gpu_last_draw;
   if(p+38U>payload.size())return fail(error,"truncated GPU draw metadata");
   draw.primitive_type=get32(payload,p);draw.source_select=get32(payload,p);draw.major_mode=get32(payload,p);draw.index_format=get32(payload,p);draw.index_count=get32(payload,p);draw.index_address=get32(payload,p);draw.index_byte_length=get32(payload,p);draw.endian_mode=get32(payload,p);
   draw.indexed=get8(payload,p)!=0U;draw.indices_available=get8(payload,p)!=0U;draw.triangles_available=get8(payload,p)!=0U;draw.lines_available=get8(payload,p)!=0U;draw.points_available=get8(payload,p)!=0U;draw.adjacency_available=get8(payload,p)!=0U;
   const auto get_indices=[&](std::vector<std::uint32_t>& values,std::uint32_t limit)->bool{if(p+4U>payload.size())return false;const auto n=get32(payload,p);if(n>limit||static_cast<std::uint64_t>(n)*4ULL>payload.size()-p)return false;values.reserve(n);for(std::uint32_t i=0;i<n;++i)values.push_back(get32(payload,p));return true;};
   if(!get_indices(draw.indices,65535U)||!get_indices(draw.triangle_indices,196605U)||!get_indices(draw.line_indices,131070U)||!get_indices(draw.point_indices,65535U)||!get_indices(draw.adjacency_indices,65535U))return fail(error,"invalid GPU draw index vectors");
   auto& layout=candidate.gpu_vertex_layout;
   for(auto& stream:layout.streams){if(p+16U>payload.size())return fail(error,"truncated GPU vertex streams");stream.guest_address=get32(payload,p);stream.stride=get32(payload,p);stream.vertex_count=get32(payload,p);stream.endian=get32(payload,p);}
   for(auto& element:layout.elements){if(p+9U>payload.size())return fail(error,"truncated GPU vertex elements");const auto stream=get32(payload,p);const auto offset=get32(payload,p);if(stream>65535U||offset>65535U)return fail(error,"GPU vertex element index exceeds limit");element.stream=static_cast<std::uint16_t>(stream);element.offset=static_cast<std::uint16_t>(offset);const auto format=get8(payload,p);if(format>static_cast<std::uint8_t>(gpu::VertexElementFormat::SNorm10_10_10_2))return fail(error,"invalid GPU vertex element format");element.format=static_cast<gpu::VertexElementFormat>(format);}
   if(p+4U>payload.size())return fail(error,"truncated GPU vertex layout header");layout.element_count=get8(payload,p);layout.position_element=get8(payload,p);layout.color_element=get8(payload,p);layout.texcoord_element=get8(payload,p);
   const auto get_float=[&](float& value)->bool{if(p+4U>payload.size())return false;const auto bits=get32(payload,p);std::memcpy(&value,&bits,sizeof(value));return std::isfinite(value);};
   for(auto& value:layout.position_matrix)if(!get_float(value))return fail(error,"invalid GPU position matrix");
   layout.viewport_x=get32(payload,p);layout.viewport_y=get32(payload,p);layout.viewport_width=get32(payload,p);layout.viewport_height=get32(payload,p);if(!get_float(layout.depth_min)||!get_float(layout.depth_max))return fail(error,"invalid GPU vertex depth range");
   if(p+18U+1024U+8U>payload.size())return fail(error,"truncated GPU execution metadata");candidate.gpu_vertex_layout_valid=get8(payload,p)!=0U;candidate.gpu_draw_count=get64(payload,p);candidate.gpu_event_write_completion_count=get64(payload,p);candidate.gpu_blend_state_supported=get8(payload,p)!=0U;
   for(auto& value:candidate.gpu_alu_constant_written)value=get8(payload,p)!=0U;for(auto& value:candidate.gpu_bool_constant_written)value=get8(payload,p)!=0U;
   candidate.gpu_interrupt_enabled=get8(payload,p)!=0U;candidate.gpu_interrupt_pending=get8(payload,p)!=0U;
   if(candidate.gpu_vertex_layout_valid&&!gpu::XenosVertexPipeline::valid(layout))return fail(error,"invalid GPU vertex layout snapshot");
   if(draw.index_count>65535U||(draw.indices_available&&draw.indices.size()!=draw.index_count)||(draw.triangles_available&&draw.triangle_indices.size()%3U!=0U))return fail(error,"invalid GPU draw submission snapshot");
  }
  if(version>=11U){
   if(!decode_shader_set(payload,p,candidate.gpu_fragment_program,candidate.gpu_fragment_flow_program,candidate.gpu_fragment_alu_program,candidate.gpu_fragment_state,candidate.gpu_fragment_texture_bound,candidate.gpu_fragment_program_enabled,candidate.gpu_fragment_control_flow_enabled)||
      !decode_shader_set(payload,p,candidate.gpu_vertex_program,candidate.gpu_vertex_flow_program,candidate.gpu_vertex_alu_program,candidate.gpu_vertex_state,candidate.gpu_vertex_texture_bound,candidate.gpu_vertex_program_enabled,candidate.gpu_vertex_control_flow_enabled))
    return fail(error,"invalid or truncated GPU shader program state");
   if(p+candidate.gpu_vertex_register_mapping.size()>payload.size())return fail(error,"truncated GPU vertex register mapping");
   for(auto& value:candidate.gpu_vertex_register_mapping)value=get8(payload,p);
   if(!valid_vertex_register_mapping(candidate.gpu_vertex_register_mapping))
    return fail(error,"invalid GPU vertex shader register mapping");
  }
  if(p!=payload.size())return fail(error,"unexpected save-state payload fields");
  destination=std::move(candidate);if(error)error->clear();return true;
 }

 // Capture the live machine and persist it using the versioned state format.
 // The v11 disk schema also persists both shader stages, their IR and execution
 // state. Refuse pending command continuations rather than silently losing the
 // WAIT scheduler continuation. Audio/device backend state remains excluded.
 static bool save_machine(const std::string& path,
                          const machine::XenonCore& core,
                          const memory::PhysicalMemory& ram,
                          std::string* error=nullptr) {
  const auto machine_snapshot=core.capture_snapshot(ram);
  if(machine_snapshot.gpu.wait_pending &&
     !machine_snapshot.gpu.pending_stream.empty())
   return fail(error,"GPU command continuation is pending; disk save format does not yet serialize command continuations");
  Snapshot file_snapshot;
  file_snapshot.cpu=machine_snapshot.cpu;
  file_snapshot.ram=machine_snapshot.physical_memory.bytes;
  file_snapshot.page_permissions=machine_snapshot.physical_memory.page_permissions;
  file_snapshot.address_space=machine_snapshot.address_space;
  file_snapshot.hashed_page_table=machine_snapshot.hashed_page_table;
  file_snapshot.mmu_enabled=machine_snapshot.mmu_enabled;
  file_snapshot.hashed_mmu_enabled=machine_snapshot.hashed_mmu_enabled;
  file_snapshot.execution_paused=machine_snapshot.execution_paused;
  file_snapshot.kernel=machine_snapshot.kernel;
  file_snapshot.gpu_registers=machine_snapshot.gpu.registers;
  file_snapshot.gpu_framebuffer=machine_snapshot.gpu.framebuffer;
  file_snapshot.gpu_last_draw=machine_snapshot.gpu.last_draw;
  file_snapshot.gpu_vertex_layout=machine_snapshot.gpu.vertex_layout;
  file_snapshot.gpu_vertex_layout_valid=machine_snapshot.gpu.vertex_layout_valid;
  file_snapshot.gpu_draw_count=machine_snapshot.gpu.draw_count;
  file_snapshot.gpu_event_write_completion_count=machine_snapshot.gpu.event_write_completion_count;
  file_snapshot.gpu_blend_state_supported=machine_snapshot.gpu.blend_state_supported;
  file_snapshot.gpu_alu_constant_written=machine_snapshot.gpu.alu_constant_written;
  file_snapshot.gpu_bool_constant_written=machine_snapshot.gpu.bool_constant_written;
  file_snapshot.gpu_interrupt_enabled=machine_snapshot.gpu.interrupt_enabled;
  file_snapshot.gpu_interrupt_pending=machine_snapshot.gpu.interrupt_pending;
  file_snapshot.gpu_fragment_program=machine_snapshot.gpu.fragment_program;
  file_snapshot.gpu_fragment_flow_program=machine_snapshot.gpu.fragment_flow_program;
  file_snapshot.gpu_fragment_alu_program=machine_snapshot.gpu.fragment_alu_program;
  file_snapshot.gpu_fragment_state=machine_snapshot.gpu.fragment_state;
  file_snapshot.gpu_fragment_texture_bound=machine_snapshot.gpu.fragment_texture_bound;
  file_snapshot.gpu_fragment_program_enabled=machine_snapshot.gpu.fragment_program_enabled;
  file_snapshot.gpu_fragment_control_flow_enabled=machine_snapshot.gpu.fragment_control_flow_enabled;
  file_snapshot.gpu_vertex_program=machine_snapshot.gpu.vertex_program;
  file_snapshot.gpu_vertex_flow_program=machine_snapshot.gpu.vertex_flow_program;
  file_snapshot.gpu_vertex_alu_program=machine_snapshot.gpu.vertex_alu_program;
  file_snapshot.gpu_vertex_state=machine_snapshot.gpu.vertex_state;
  file_snapshot.gpu_vertex_texture_bound=machine_snapshot.gpu.vertex_texture_bound;
  file_snapshot.gpu_vertex_register_mapping=machine_snapshot.gpu.vertex_register_mapping;
  file_snapshot.gpu_vertex_program_enabled=machine_snapshot.gpu.vertex_program_enabled;
  file_snapshot.gpu_vertex_control_flow_enabled=machine_snapshot.gpu.vertex_control_flow_enabled;
  return save(path,file_snapshot,error);
 }

 // Load into a temporary file snapshot, then let XenonCore validate all
 // subsystem state before committing it to the live machine.
 static bool load_machine(const std::string& path,
                          machine::XenonCore& core,
                          memory::PhysicalMemory& ram,
                          std::string* error=nullptr) {
  Snapshot file_snapshot;
  if(!load(path,file_snapshot,error))return false;
  if(file_snapshot.ram.size()!=ram.size())
   return fail(error,"save-state RAM size does not match live machine");
  machine::XenonCore::Snapshot machine_snapshot;
  machine_snapshot.cpu=file_snapshot.cpu;
  machine_snapshot.physical_memory.bytes=std::move(file_snapshot.ram);
  machine_snapshot.physical_memory.page_permissions=std::move(file_snapshot.page_permissions);
  machine_snapshot.address_space=std::move(file_snapshot.address_space);
  machine_snapshot.hashed_page_table=file_snapshot.hashed_page_table;
  machine_snapshot.mmu_enabled=file_snapshot.mmu_enabled;
  machine_snapshot.hashed_mmu_enabled=file_snapshot.hashed_mmu_enabled;
  machine_snapshot.execution_paused=file_snapshot.execution_paused;
  machine_snapshot.kernel=std::move(file_snapshot.kernel);
  // Restore the persisted register/framebuffer subset over a clean GPU state.
  gpu::XenosCommandProcessor reset_gpu;
  if(!reset_gpu.capture_snapshot(machine_snapshot.gpu))
   return fail(error,"cannot stage reset GPU state for disk load");
  if(!file_snapshot.gpu_registers.empty()){
   machine_snapshot.gpu.registers=std::move(file_snapshot.gpu_registers);
   machine_snapshot.gpu.framebuffer=std::move(file_snapshot.gpu_framebuffer);
   machine_snapshot.gpu.last_draw=std::move(file_snapshot.gpu_last_draw);
   machine_snapshot.gpu.vertex_layout=file_snapshot.gpu_vertex_layout;
   machine_snapshot.gpu.vertex_layout_valid=file_snapshot.gpu_vertex_layout_valid;
   machine_snapshot.gpu.draw_count=file_snapshot.gpu_draw_count;
   machine_snapshot.gpu.event_write_completion_count=file_snapshot.gpu_event_write_completion_count;
   machine_snapshot.gpu.blend_state_supported=file_snapshot.gpu_blend_state_supported;
   machine_snapshot.gpu.alu_constant_written=file_snapshot.gpu_alu_constant_written;
   machine_snapshot.gpu.bool_constant_written=file_snapshot.gpu_bool_constant_written;
   machine_snapshot.gpu.interrupt_enabled=file_snapshot.gpu_interrupt_enabled;
   machine_snapshot.gpu.interrupt_pending=file_snapshot.gpu_interrupt_pending;
   machine_snapshot.gpu.fragment_program=std::move(file_snapshot.gpu_fragment_program);
   machine_snapshot.gpu.fragment_flow_program=std::move(file_snapshot.gpu_fragment_flow_program);
   machine_snapshot.gpu.fragment_alu_program=std::move(file_snapshot.gpu_fragment_alu_program);
   machine_snapshot.gpu.fragment_state=file_snapshot.gpu_fragment_state;
   machine_snapshot.gpu.fragment_texture_bound=file_snapshot.gpu_fragment_texture_bound;
   machine_snapshot.gpu.fragment_program_enabled=file_snapshot.gpu_fragment_program_enabled;
   machine_snapshot.gpu.fragment_control_flow_enabled=file_snapshot.gpu_fragment_control_flow_enabled;
   machine_snapshot.gpu.vertex_program=std::move(file_snapshot.gpu_vertex_program);
   machine_snapshot.gpu.vertex_flow_program=std::move(file_snapshot.gpu_vertex_flow_program);
   machine_snapshot.gpu.vertex_alu_program=std::move(file_snapshot.gpu_vertex_alu_program);
   machine_snapshot.gpu.vertex_state=file_snapshot.gpu_vertex_state;
   machine_snapshot.gpu.vertex_texture_bound=file_snapshot.gpu_vertex_texture_bound;
   machine_snapshot.gpu.vertex_register_mapping=file_snapshot.gpu_vertex_register_mapping;
   machine_snapshot.gpu.vertex_program_enabled=file_snapshot.gpu_vertex_program_enabled;
   machine_snapshot.gpu.vertex_control_flow_enabled=file_snapshot.gpu_vertex_control_flow_enabled;
  }
  if(!core.restore_snapshot(machine_snapshot,ram))
   return fail(error,"machine rejected save-state snapshot");
  if(error)error->clear();
  return true;
 }
private:
 static bool is_positive_zero(float value) noexcept {
  return value==0.0F&&!std::signbit(value);
 }
 static bool shader_state_is_default(const gpu::XenosShaderProgram::State& state) noexcept {
  for(const auto& reg:state.registers)for(const auto lane:reg)if(!is_positive_zero(lane))return false;
  for(const auto& constant:state.constants)for(const auto lane:constant)if(!is_positive_zero(lane))return false;
  for(const auto value:state.bool_constants)if(value)return false;
  for(const auto* texture:state.textures)if(texture!=nullptr)return false;
  for(const auto& sampler:state.samplers){
   if(sampler.min_filter!=gpu::XenosTexture::Filter::Nearest||
      sampler.mag_filter!=gpu::XenosTexture::Filter::Nearest||
      sampler.u!=gpu::XenosTexture::Address::Clamp||
      sampler.v!=gpu::XenosTexture::Address::Clamp||
      !is_positive_zero(sampler.min_lod)||sampler.max_lod!=16.0F||!is_positive_zero(sampler.lod_bias))
    return false;
  }
  return state.instruction_pointer==0U&&state.instruction_budget==4096U&&
         state.previous_scalar==-std::numeric_limits<float>::max()&&
         std::all_of(state.exported_color.begin(),state.exported_color.end(),is_positive_zero)&&
         state.exported_depth==1.0F&&!state.has_color_export&&
         !state.has_depth_export&&!state.fragment_killed;
 }
 static bool valid_shader_set_shape(const std::vector<gpu::XenosShaderProgram::Instruction>& program,
                                     const std::vector<gpu::XenosShaderProgram::FlowInstruction>& flow,
                                     const std::vector<gpu::XenosShaderProgram::Instruction>& alu,
                                     bool enabled,bool control_flow) noexcept {
  return !(enabled&&control_flow)&&
         (!enabled||(!program.empty()&&flow.empty()&&alu.empty()&&program.size()<=4096U))&&
         (!control_flow||(program.empty()&&!flow.empty()&&!alu.empty()&&
                          flow.size()<=32768U&&alu.size()<=65536U))&&
         program.size()<=4096U&&flow.size()<=32768U&&alu.size()<=65536U;
 }
 static bool valid_vertex_register_mapping(const std::array<std::uint8_t,6>& mapping) noexcept {
  return std::all_of(mapping.begin(),mapping.end(),[](std::uint8_t value){return value<128U;});
 }
 static bool encode_shader_set(std::vector<std::uint8_t>& payload, const std::vector<gpu::XenosShaderProgram::Instruction>& program, const std::vector<gpu::XenosShaderProgram::FlowInstruction>& flow, const std::vector<gpu::XenosShaderProgram::Instruction>& alu, const gpu::XenosShaderProgram::State& state, const std::array<bool,16>& texture_bound, bool enabled, bool control_flow) {
  if(!valid_shader_set_shape(program,flow,alu,enabled,control_flow))return false;
  put8(payload,enabled?1U:0U);put8(payload,control_flow?1U:0U);
  ShaderStateCodec::encode_instruction_program(payload,program);ShaderStateCodec::encode_flow_program(payload,flow);ShaderStateCodec::encode_instruction_program(payload,alu);ShaderStateCodec::encode_state(payload,state,texture_bound);
  return true;
 }
 static bool decode_shader_set(const std::vector<std::uint8_t>& payload,std::size_t& p, std::vector<gpu::XenosShaderProgram::Instruction>& program, std::vector<gpu::XenosShaderProgram::FlowInstruction>& flow, std::vector<gpu::XenosShaderProgram::Instruction>& alu, gpu::XenosShaderProgram::State& state, std::array<bool,16>& texture_bound, bool& enabled, bool& control_flow) {
  if(p>payload.size()||2U>payload.size()-p)return false;
  const auto enabled_raw=payload[p++],flow_raw=payload[p++];if(enabled_raw>1U||flow_raw>1U)return false;
  const bool decoded_enabled=enabled_raw!=0U,decoded_control_flow=flow_raw!=0U;
  std::vector<gpu::XenosShaderProgram::Instruction> decoded_program,decoded_alu;std::vector<gpu::XenosShaderProgram::FlowInstruction> decoded_flow;gpu::XenosShaderProgram::State decoded_state{};std::array<bool,16> decoded_bindings{};
  if(!ShaderStateCodec::decode_instruction_program(payload,p,decoded_program)||!ShaderStateCodec::decode_flow_program(payload,p,decoded_flow)||!ShaderStateCodec::decode_instruction_program(payload,p,decoded_alu)||!ShaderStateCodec::decode_state(payload,p,decoded_state,decoded_bindings)||
     !valid_shader_set_shape(decoded_program,decoded_flow,decoded_alu,decoded_enabled,decoded_control_flow))return false;
  program=std::move(decoded_program);flow=std::move(decoded_flow);alu=std::move(decoded_alu);state=decoded_state;texture_bound=decoded_bindings;enabled=decoded_enabled;control_flow=decoded_control_flow;return true;
 }
 static bool has_unserialized_shader_data(const Snapshot& snapshot) noexcept {
  const auto any_bound=[](const auto& mask){return std::any_of(mask.begin(),mask.end(),[](bool value){return value;});};
  return !snapshot.gpu_fragment_program.empty()||
         !snapshot.gpu_fragment_flow_program.empty()||
         !snapshot.gpu_fragment_alu_program.empty()||
         snapshot.gpu_fragment_program_enabled||
         snapshot.gpu_fragment_control_flow_enabled||
         any_bound(snapshot.gpu_fragment_texture_bound)||
         !shader_state_is_default(snapshot.gpu_fragment_state)||
         !snapshot.gpu_vertex_program.empty()||
         !snapshot.gpu_vertex_flow_program.empty()||
         !snapshot.gpu_vertex_alu_program.empty()||
         snapshot.gpu_vertex_program_enabled||
         snapshot.gpu_vertex_control_flow_enabled||
         any_bound(snapshot.gpu_vertex_texture_bound)||
         !shader_state_is_default(snapshot.gpu_vertex_state)||
         std::any_of(snapshot.gpu_vertex_register_mapping.begin(),
                     snapshot.gpu_vertex_register_mapping.end(),
                     [](std::uint8_t value){return value!=0U;});
 }
 static constexpr std::uint64_t kCpuV1Bytes=32ULL*8+5ULL*8+4+4;
 static constexpr std::uint64_t kCpuV2Bytes=32ULL*8+32ULL*8+128ULL*16+
     10ULL*8+4+4+16ULL*4+4+4+4;
 static constexpr std::uint64_t kCpuV3Bytes=kCpuV2Bytes+4ULL;
 static void put_thread_state(std::vector<std::uint8_t>& b,const cpu::XenonThreadState& c){
  for(auto v:c.gpr)put64(b,v);for(auto v:c.fpr)put64(b,v);for(const auto& r:c.vr)for(auto v:r.lane)put32(b,v);
  put64(b,c.pc);put64(b,c.lr);put64(b,c.ctr);put64(b,c.xer);put32(b,c.cr);put64(b,c.msr);
  for(auto v:c.segment_registers)put32(b,v);put32(b,c.fpscr);put32(b,c.vscr);put64(b,c.srr0);put64(b,c.srr1);put64(b,c.dar);
  put8(b,c.exception_pending);put8(b,c.external_interrupt_pending);put8(b,c.decrementer_interrupt_pending);put8(b,c.reservation_valid);
  put64(b,c.reservation_address);put32(b,c.decrementer);put64(b,c.timebase_ticks);put32(b,c.exception_vector);
 }
 static bool get_thread_state(const std::vector<std::uint8_t>& b,std::size_t& p,cpu::XenonThreadState& c,bool has_vscr){
  constexpr std::size_t base_bytes=32U*8U+32U*8U+128U*16U+4U*8U+4U+8U+16U*4U+4U+3U*8U+4U+8U+4U+8U+4U;
  const std::size_t bytes=base_bytes+(has_vscr?4U:0U);
  if(p>b.size()||bytes>b.size()-p)return false;
  for(auto& v:c.gpr)v=get64(b,p);for(auto& v:c.fpr)v=get64(b,p);for(auto& r:c.vr)for(auto& v:r.lane)v=get32(b,p);
  c.pc=get64(b,p);c.lr=get64(b,p);c.ctr=get64(b,p);c.xer=get64(b,p);c.cr=get32(b,p);c.msr=get64(b,p);
  for(auto& v:c.segment_registers)v=get32(b,p);c.fpscr=get32(b,p);if(has_vscr)c.vscr=get32(b,p);c.srr0=get64(b,p);c.srr1=get64(b,p);c.dar=get64(b,p);
  c.exception_pending=get8(b,p)!=0;c.external_interrupt_pending=get8(b,p)!=0;c.decrementer_interrupt_pending=get8(b,p)!=0;c.reservation_valid=get8(b,p)!=0;
  c.reservation_address=get64(b,p);c.decrementer=get32(b,p);c.timebase_ticks=get64(b,p);c.exception_vector=get32(b,p);return true;
 }
 static bool fail(std::string* e,const char* m){if(e)*e=m;return false;}
 static void put8(std::vector<std::uint8_t>& b,std::uint8_t v){b.push_back(v);}
 static void put32(std::vector<std::uint8_t>& b,std::uint32_t v){for(unsigned i=0;i<4;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
 static void put64(std::vector<std::uint8_t>& b,std::uint64_t v){for(unsigned i=0;i<8;++i)b.push_back(static_cast<std::uint8_t>(v>>(8*i)));}
 static std::uint8_t get8(const std::vector<std::uint8_t>&b,std::size_t&p){return b[p++];}
 static std::uint32_t get32(const std::vector<std::uint8_t>&b,std::size_t&p){std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=static_cast<std::uint32_t>(b[p++])<<(8*i);return v;}
 static std::uint64_t get64(const std::vector<std::uint8_t>&b,std::size_t&p){std::uint64_t v=0;for(unsigned i=0;i<8;++i)v|=static_cast<std::uint64_t>(b[p++])<<(8*i);return v;}
 static std::uint64_t checksum(const std::vector<std::uint8_t>&b){std::uint64_t h=1469598103934665603ULL;for(auto v:b){h^=v;h*=1099511628211ULL;}return h;}
 static void write32(std::ofstream&o,std::uint32_t v){for(unsigned i=0;i<4;++i)o.put(static_cast<char>(v>>(8*i)));}
 static void write64(std::ofstream&o,std::uint64_t v){for(unsigned i=0;i<8;++i)o.put(static_cast<char>(v>>(8*i)));}
 static bool read32(std::ifstream&i,std::uint32_t&v){v=0;for(unsigned n=0;n<4;++n){int c=i.get();if(c<0)return false;v|=static_cast<std::uint32_t>(c)<<(8*n);}return true;}
 static bool read64(std::ifstream&i,std::uint64_t&v){v=0;for(unsigned n=0;n<8;++n){int c=i.get();if(c<0)return false;v|=static_cast<std::uint64_t>(c)<<(8*n);}return true;}
};
}
