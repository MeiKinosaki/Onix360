#pragma once
#include "onix360/cpu/xenon_state.hpp"
#include "onix360/memory/physical_memory.hpp"
#include "onix360/memory/address_space.hpp"
#include "onix360/memory/powerpc_hashed_page_table.hpp"
#include "onix360/machine/xenon_core.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <vector>
#include <utility>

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
};
class StateFile {
public:
 static constexpr std::uint32_t kVersion=4;
 static constexpr std::uint32_t kMaxAddressMappings=1U<<20U;
 static constexpr std::uint64_t kMaxRamBytes=512ULL*1024ULL*1024ULL;
 static bool save(const std::string& path,const Snapshot& snapshot,std::string* error=nullptr) {
  if(snapshot.ram.size()>kMaxRamBytes)return fail(error,"RAM snapshot exceeds safety limit");
  const std::size_t page_count=(snapshot.ram.size()+memory::PhysicalMemory::page_size-1U)/memory::PhysicalMemory::page_size;
  if(!snapshot.page_permissions.empty()&&snapshot.page_permissions.size()!=page_count)return fail(error,"RAM page-permission count does not match RAM size");
  for(const auto permission:snapshot.page_permissions)if((permission&0xF8U)!=0U)return fail(error,"invalid RAM page permissions");
  std::vector<std::uint8_t> payload;
  payload.reserve(kCpuV2Bytes+snapshot.ram.size()+page_count);
  for(auto v:snapshot.cpu.gpr)put64(payload,v);
  for(auto v:snapshot.cpu.fpr)put64(payload,v);
  for(const auto& reg:snapshot.cpu.vr)for(auto lane:reg.lane)put32(payload,lane);
  put64(payload,snapshot.cpu.pc);put64(payload,snapshot.cpu.lr);
  put64(payload,snapshot.cpu.ctr);put64(payload,snapshot.cpu.xer);
  put64(payload,snapshot.cpu.msr);put64(payload,snapshot.cpu.srr0);
  put64(payload,snapshot.cpu.srr1);put64(payload,snapshot.cpu.dar);
  put64(payload,snapshot.cpu.reservation_address);
  put64(payload,snapshot.cpu.timebase_ticks);
  put32(payload,snapshot.cpu.cr);put32(payload,snapshot.cpu.fpscr);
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
  const std::uint64_t cpu_bytes=version==1U?kCpuV1Bytes:kCpuV2Bytes;
  if(ram_size>kMaxRamBytes)return fail(error,"RAM snapshot exceeds safety limit");
  const std::uint64_t page_count=(ram_size+memory::PhysicalMemory::page_size-1U)/memory::PhysicalMemory::page_size;
  const std::uint64_t legacy_size=cpu_bytes+ram_size+(version>=3U?page_count:0U);
  const std::uint64_t max_v4_size=legacy_size+4ULL+static_cast<std::uint64_t>(kMaxAddressMappings)*17ULL+8ULL*26ULL+4ULL+8ULL+4ULL;
  if((version<4U&&payload_size!=legacy_size)||(version==4U&&(payload_size<legacy_size+4ULL+8ULL*26ULL+4ULL+8ULL+4ULL||payload_size>max_v4_size)))return fail(error,"invalid save-state payload size");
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
   candidate.cpu.cr=get32(payload,p);candidate.cpu.fpscr=get32(payload,p);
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
  if(p!=payload.size())return fail(error,"unexpected save-state payload fields");
  destination=std::move(candidate);if(error)error->clear();return true;
 }

 // Capture the live machine and persist it using the versioned state format.
 // Kernel, GPU, audio and device internals remain outside this checkpoint.
 static bool save_machine(const std::string& path,
                          const machine::XenonCore& core,
                          const memory::PhysicalMemory& ram,
                          std::string* error=nullptr) {
  const auto machine_snapshot=core.capture_snapshot(ram);
  Snapshot file_snapshot;
  file_snapshot.cpu=machine_snapshot.cpu;
  file_snapshot.ram=machine_snapshot.physical_memory.bytes;
  file_snapshot.page_permissions=machine_snapshot.physical_memory.page_permissions;
  file_snapshot.address_space=machine_snapshot.address_space;
  file_snapshot.hashed_page_table=machine_snapshot.hashed_page_table;
  file_snapshot.mmu_enabled=machine_snapshot.mmu_enabled;
  file_snapshot.hashed_mmu_enabled=machine_snapshot.hashed_mmu_enabled;
  file_snapshot.execution_paused=machine_snapshot.execution_paused;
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
  if(!core.restore_snapshot(machine_snapshot,ram))
   return fail(error,"machine rejected save-state snapshot");
  if(error)error->clear();
  return true;
 }
private:
 static constexpr std::uint64_t kCpuV1Bytes=32ULL*8+5ULL*8+4+4;
 static constexpr std::uint64_t kCpuV2Bytes=32ULL*8+32ULL*8+128ULL*16+
     10ULL*8+4+4+16ULL*4+4+4+4;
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
