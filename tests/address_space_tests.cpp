#include "onix360/memory/address_space.hpp"
#include <cstdlib>
#include <iostream>
#include <vector>
int main() {
 using namespace onix360::memory;
 PhysicalMemory ram(2U * 1024U * 1024U); AddressSpace mmu; int failures=0;
 auto check=[&](bool ok,const char* label){if(!ok){std::cerr<<"FAIL: "<<label<<'\\n';++failures;}};
 check(mmu.map_page(0x1000,0x5000,3)==MemoryResult::Ok,"maps page");
 auto tr=mmu.translate(0x1234,Access::Read,ram);
 check(tr.result==MemoryResult::Ok && tr.physical_address==0x5234,"translates offset");
 check(mmu.translate(0x1234,Access::Execute,ram).result==MemoryResult::PermissionDenied,"checks execute permission");
 auto range=mmu.translate_range(0x1230,8,Access::Read,ram);
 check(range.result==MemoryResult::Ok && range.physical_address==0x5230,"translates full in-page range");
 check(mmu.translate_range(0x1FFC,8,Access::Read,ram).result==MemoryResult::Unmapped,"rejects access crossing guest page");
 check(mmu.translate_range(0x1234,0,Access::Read,ram).result==MemoryResult::OutOfRange,"rejects empty access range");
 check(mmu.translate(0x2234,Access::Read,ram).result==MemoryResult::Unmapped,"unmapped page faults");
 check(mmu.map_page(0x2000,0x6000,3)==MemoryResult::Ok,"maps adjacent TLB page");
 auto crossing=mmu.translate_range(0x1FF8,16,Access::Read,ram);
 check(crossing.result==MemoryResult::Ok && crossing.physical_address==0x5FF8,
       "translates contiguous access across adjacent TLB pages");
 check(mmu.map_page(0x3000,0x9000,3)==MemoryResult::Ok,"maps noncontiguous TLB page");
 check(mmu.translate_range(0x2FF8,16,Access::Read,ram).result==MemoryResult::Unmapped,
       "rejects cross-page host span when physical pages are noncontiguous");

 check(mmu.map_page(0x2001,0x6000,3)==MemoryResult::AlignmentFault,"rejects unaligned map");
 check(mmu.map_bat(0,0x80000,0x40000,128U*1024U,3)==MemoryResult::Ok,
       "maps aligned BAT-style block");
 auto bat=mmu.translate_range(0x81234,16,Access::Read,ram);
 check(bat.result==MemoryResult::Ok && bat.physical_address==0x41234,
       "BAT-style block translation preserves offset");
 check(mmu.translate(0x81234,Access::Execute,ram).result==MemoryResult::PermissionDenied,
       "BAT-style block enforces permissions");
 mmu.flush();
 check(mmu.translate(0x81234,Access::Read,ram).result==MemoryResult::Ok,
       "TLB flush preserves persistent BAT-style block mapping");
 check(mmu.map_bat(1,0x81000,0x41000,128U*1024U,3)==MemoryResult::AlignmentFault,
       "BAT-style block rejects misaligned bases");
 check(mmu.map_bat(8,0x80000,0x40000,128U*1024U,3)==MemoryResult::AlignmentFault,
       "BAT-style block rejects invalid slot");
 mmu.unmap_bat(0);
 check(mmu.translate(0x81234,Access::Read,ram).result==MemoryResult::Unmapped,
       "unmaps BAT-style block");
 check(mmu.map_bat(0,0xFFFFFFFFFFFE0000ULL,0x40000ULL,
       AddressSpace::minimum_bat_size,3U)==MemoryResult::OutOfRange,
       "rejects BAT virtual window whose exclusive end overflows");
 check(mmu.map_bat(0,0x80000ULL,0xFFFFFFFFFFFE0000ULL,
       AddressSpace::minimum_bat_size,3U)==MemoryResult::OutOfRange,
       "rejects BAT physical window whose exclusive end overflows");
 mmu.unmap_page(0x1000);
 check(mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::Unmapped,"unmap invalidates");
 check(mmu.map_page(0x1000,0x5000,3)==MemoryResult::Ok,"remaps page");
 std::uint8_t old_permissions=0xFFU;
 check(mmu.protect_range(0x1000,AddressSpace::page_size,1U,old_permissions) &&
       old_permissions==3U &&
       mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::Ok &&
       mmu.translate(0x1234,Access::Write,ram).result==MemoryResult::PermissionDenied,
       "protects mapped page read-only and reports previous permissions");
 check(mmu.protect_range(0x1000,AddressSpace::page_size,0U,old_permissions) &&
       old_permissions==1U &&
       mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::PermissionDenied,
       "supports a mapped PAGE_NOACCESS range");
 check(!mmu.protect_range(0x1000,2U*AddressSpace::page_size,3U,old_permissions) &&
       mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::PermissionDenied,
       "failed multi-page protection leaves every page unchanged");
 check(mmu.protect_range(0x1000,AddressSpace::page_size,3U,old_permissions) &&
       old_permissions==0U &&
       mmu.translate(0x1234,Access::Write,ram).result==MemoryResult::Ok,
       "restores read-write access after no-access protection");
 check(!mmu.protect_range(0xFFFFFFFFFFFFF000ULL,AddressSpace::page_size,1U,old_permissions),
       "rejects protection range whose exclusive end overflows");
 auto snapshot = mmu.capture_snapshot();
 AddressSpace restored_mmu;
 check(restored_mmu.restore_snapshot(snapshot), "restores address-space snapshot");
 check(restored_mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::Ok &&
       restored_mmu.translate(0x1234,Access::Read,ram).physical_address==0x5234,
       "restores guest page translations");
 auto invalid_snapshot = snapshot;
 invalid_snapshot.pages[0].permissions = 0x80U;
 check(!restored_mmu.restore_snapshot(invalid_snapshot),
       "rejects invalid page permissions in snapshot");
 check(restored_mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::Ok,
       "invalid restore leaves live address space unchanged");
 mmu.flush();
 check(mmu.translate(0x1234,Access::Read,ram).result==MemoryResult::Unmapped,"flush invalidates TLB");

 // Exact ownership checks are used by the kernel heap when returning guest
 // backing pages. A mismatch must never unmap another subsystem's page.
 AddressSpace owned;
 const std::vector<AddressSpace::PageMapping> owned_pages{
     {0x30000000ULL, 0x10000ULL, 1U},
     {0x30001000ULL, 0x11000ULL, 1U}};
 check(owned.map_pages(owned_pages)==MemoryResult::Ok,
       "installs owned read-only pages as one batch");
 check(owned.has_exact_page_mappings(owned_pages),
       "recognizes exact physical backing and permissions");
 auto wrong_backing=owned_pages;
 wrong_backing[1].physical_address=0x21000ULL;
 check(!owned.has_exact_page_mappings(wrong_backing),
       "rejects mismatched physical backing");
 check(!owned.unmap_pages_exact(wrong_backing) &&
       owned.has_page_mapping(0x30000000ULL) &&
       owned.has_page_mapping(0x30001000ULL),
       "failed exact unmap preserves every live page");
 auto duplicate_pages=owned_pages;
 duplicate_pages[1].virtual_address=duplicate_pages[0].virtual_address;
 check(!owned.has_exact_page_mappings(duplicate_pages) &&
       !owned.unmap_pages_exact(duplicate_pages) &&
       owned.has_page_mapping(0x30000000ULL) &&
       owned.has_page_mapping(0x30001000ULL),
       "duplicate virtual page request cannot partially unmap live pages");
 auto wrong_permissions=owned_pages;
 wrong_permissions[0].permissions=3U;
 check(!owned.has_exact_page_mappings(wrong_permissions),
       "rejects mismatched mapping permissions");
 check(owned.map_bat(0,0x30000000ULL,0x40000ULL,
       AddressSpace::minimum_bat_size,3U)==MemoryResult::Ok,
       "installs BAT window over software page mapping");
 check(!owned.has_exact_page_mappings(owned_pages),
       "does not claim ownership of page hidden by higher-priority BAT");
 owned.unmap_bat(0);
 check(owned.unmap_pages_exact(owned_pages) &&
       !owned.has_page_mapping(0x30000000ULL) &&
       !owned.has_page_mapping(0x30001000ULL),
       "exact unmap removes only verified owned pages");
 // Batch mapping preflight must reject conflicts before installing any
 // earlier entries from the same batch. This is the software-MMU half of
 // the XEX loader's private AddressSpace staging transaction.
 AddressSpace batch_conflict;
 check(batch_conflict.map_page(0x5000U,0x15000U,3U)==MemoryResult::Ok,
       "sets up pre-existing mapping for batch conflict test");
 const std::vector<AddressSpace::PageMapping> conflicting_batch{
     {0x4000U,0x14000U,3U}, {0x5000U,0x25000U,3U}};
 check(batch_conflict.map_pages(conflicting_batch)==MemoryResult::PermissionDenied &&
       !batch_conflict.has_page_mapping(0x4000U) &&
       batch_conflict.has_page_mapping(0x5000U) &&
       batch_conflict.translate(0x5000U,Access::Read,ram).physical_address==0x15000U,
       "existing VA conflict rejects whole batch without partial installation");
 AddressSpace bat_conflict;
 check(bat_conflict.map_bat(0U,0x20000U,0x40000U,
       AddressSpace::minimum_bat_size,3U)==MemoryResult::Ok,
       "sets up BAT overlap for batch conflict test");
 const std::vector<AddressSpace::PageMapping> bat_conflicting_batch{
     {0x1F000U,0x3F000U,3U}, {0x20000U,0x50000U,3U}};
 check(bat_conflict.map_pages(bat_conflicting_batch)==MemoryResult::PermissionDenied &&
       !bat_conflict.has_page_mapping(0x1F000U) &&
       bat_conflict.has_page_mapping(0x20000U),
       "BAT-hidden VA conflict rejects whole batch without partial installation");
 AddressSpace duplicate_batch;
 const std::vector<AddressSpace::PageMapping> duplicate_batch_pages{
     {0x8000U,0x18000U,3U}, {0x8000U,0x19000U,3U}};
 check(duplicate_batch.map_pages(duplicate_batch_pages)==MemoryResult::PermissionDenied &&
       !duplicate_batch.has_page_mapping(0x8000U),
       "duplicate VA in batch is rejected before any page is installed");
 AddressSpace invalid_batch;
 const std::vector<AddressSpace::PageMapping> invalid_batch_pages{
     {0x9000U,0x19000U,3U}, {0xA000U,0x1A000U,0x80U}};
 check(invalid_batch.map_pages(invalid_batch_pages)==MemoryResult::PermissionDenied &&
       !invalid_batch.has_page_mapping(0x9000U) &&
       !invalid_batch.has_page_mapping(0xA000U),
       "invalid permissions reject entire batch before installation");
 
 // BAT permissions are a three-bit mask; zero is a valid PAGE_NOACCESS mapping.
 AddressSpace no_access_bat;
 check(no_access_bat.map_bat(0,0x100000ULL,0x200000ULL,
       AddressSpace::minimum_bat_size,0U)==MemoryResult::Ok,
       "allows a no-access BAT mapping");
 const auto no_access_snapshot=no_access_bat.capture_snapshot();
 AddressSpace no_access_restored;
 check(no_access_restored.restore_snapshot(no_access_snapshot),
       "restores a valid no-access BAT snapshot");
 check(no_access_restored.translate(0x100000ULL,Access::Read,ram).result==
       MemoryResult::PermissionDenied,
       "preserves no-access BAT permissions after snapshot restore");

 // Snapshot restoration must enforce the same non-overlapping BAT
 // invariant as map_bat(), and reject invalid state transactionally.
 {
   AddressSpace snapshot_source;
   const auto snapshot_bat_size=AddressSpace::minimum_bat_size;
   check(snapshot_source.map_bat(0U,0x40000000ULL,0x20000ULL,
         snapshot_bat_size,3U)==MemoryResult::Ok,
         "creates a valid BAT snapshot source");
   auto conflicting_bat_snapshot=snapshot_source.capture_snapshot();
   conflicting_bat_snapshot.bats[1U]={0x40000000ULL,0x40000ULL,
         snapshot_bat_size,1U,true};
   AddressSpace snapshot_target;
   check(snapshot_target.map_bat(0U,0x50000000ULL,0x60000ULL,
         snapshot_bat_size,3U)==MemoryResult::Ok,
         "installs an independent live BAT before invalid restore");
   const auto live_before_restore=snapshot_target.translate(
         0x50001234ULL,Access::Read,ram);
   check(live_before_restore.result==MemoryResult::Ok &&
         live_before_restore.physical_address==0x61234ULL,
         "warms target translation before conflicting snapshot restore");
   check(!snapshot_target.restore_snapshot(conflicting_bat_snapshot),
         "rejects snapshot containing overlapping active BAT windows");
   const auto live_after_restore=snapshot_target.translate(
         0x50001234ULL,Access::Read,ram);
   check(live_after_restore.result==MemoryResult::Ok &&
         live_after_restore.physical_address==0x61234ULL,
         "failed BAT snapshot restore preserves prior live mapping");
 }

 // Fixed-size software translation cache: warm hits avoid rescanning the
 // page-map vector, while every guest mapping mutation invalidates stale slots.
 AddressSpace cached;
 check(cached.map_page(0x1000U,0x5000U,3U)==MemoryResult::Ok,
       "sets up a page for software translation cache");
 cached.reset_translation_cache_stats();
 const auto cache_first=cached.translate(0x1234U,Access::Read,ram);
 const auto cache_second=cached.translate(0x1234U,Access::Read,ram);
 auto cache_stats=cached.translation_cache_stats();
 check(cache_first.result==MemoryResult::Ok && cache_first.physical_address==0x5234U &&
       cache_second.result==MemoryResult::Ok && cache_second.physical_address==0x5234U &&
       cache_stats.misses==1U && cache_stats.hits==1U,
       "repeated translation hits fixed-size cache after one page-map scan");
 cached.reset_translation_cache_stats();
 cached.invalidate_translation_page(0x1ABCU);
 const auto invalidated_translation=cached.translate(0x1234U,Access::Read,ram);
 const auto after_targeted_invalidation=cached.translation_cache_stats();
 check(invalidated_translation.result==MemoryResult::Ok &&
       invalidated_translation.physical_address==0x5234U &&
       after_targeted_invalidation.misses==1U &&
       after_targeted_invalidation.hits==0U,
       "targeted TLB invalidation forces a fresh lookup without unmapping");
 cached.reset_translation_cache_stats();
 (void)cached.translate(0x1234U,Access::Read,ram);
 check(cached.translation_cache_stats().hits==1U,
       "translation cache repopulates after targeted invalidation");
 cached.flush_translation_cache();
 check(cached.translate(0x1234U,Access::Read,ram).result==MemoryResult::Ok &&
       cached.translate(0x1234U,Access::Read,ram).physical_address==0x5234U,
       "cache-only TLB flush preserves guest page mappings");
 check(cached.map_page(0x1000U,0x9000U,3U)==MemoryResult::Ok &&
       cached.translate(0x1234U,Access::Read,ram).physical_address==0x9234U,
       "remapping a virtual page invalidates stale cached physical address");
 check(cached.protect_range(0x1000U,AddressSpace::page_size,1U,old_permissions) &&
       cached.translate(0x1234U,Access::Write,ram).result==MemoryResult::PermissionDenied,
       "permission changes invalidate cached writable translation");
 cached.unmap_page(0x1000U);
 check(cached.translate(0x1234U,Access::Read,ram).result==MemoryResult::Unmapped,
       "unmapping a page invalidates cached translation");
 check(cached.map_page(0x1000U,0x5000U,3U)==MemoryResult::Ok &&
       cached.translate(0x1234U,Access::Read,ram).result==MemoryResult::Ok,
       "mapping after unmap repopulates translation cache");
 cached.flush();
 check(cached.translate(0x1234U,Access::Read,ram).result==MemoryResult::Unmapped,
       "software TLB flush invalidates cached and backing page mappings");
 check(cached.map_page(0x1000U,0x5000U,3U)==MemoryResult::Ok &&
       cached.translate(0x1234U,Access::Read,ram).physical_address==0x5234U,
       "warms cache before address-space snapshot restore");
 auto replacement_snapshot=cached.capture_snapshot();
 replacement_snapshot.pages[0].physical_address=0x9000U;
 check(cached.restore_snapshot(replacement_snapshot) &&
       cached.translate(0x1234U,Access::Read,ram).physical_address==0x9234U,
       "snapshot restore invalidates cached page translations");
 check(cached.map_bat(0U,0x00000U,0xA0000U,AddressSpace::minimum_bat_size,3U)==
           MemoryResult::Ok &&
       cached.translate(0x1234U,Access::Read,ram).physical_address==0xA1234U,
       "BAT mapping takes precedence over a warmed software page-cache entry");
 cached.unmap_bat(0U);
 check(cached.translate(0x1234U,Access::Read,ram).physical_address==0x9234U,
       "removing BAT mapping restores the current software page translation");
 // Active BAT windows must never overlap in effective-address space.
 {
   PhysicalMemory overlap_ram(0x80000U);
   AddressSpace overlap_mmu;
   const auto bat_size=AddressSpace::minimum_bat_size;
   check(overlap_mmu.map_bat(0U,0x40000000ULL,0x20000ULL,bat_size,3U)==
         MemoryResult::Ok,
         "installs first BAT before overlap validation");
   check(overlap_mmu.map_bat(1U,0x40000000ULL,0x40000ULL,bat_size,1U)==
         MemoryResult::PermissionDenied,
         "rejects a second active BAT covering the same effective range");
   check(overlap_mmu.translate(0x40001234ULL,Access::Read,overlap_ram).result==
         MemoryResult::Ok &&
         overlap_mmu.translate(0x40001234ULL,Access::Read,overlap_ram).physical_address==
         0x21234ULL,
         "rejected BAT overlap preserves the original active mapping");
   check(overlap_mmu.map_bat(1U,0x40020000ULL,0x40000ULL,bat_size,3U)==
         MemoryResult::Ok,
         "allows adjacent non-overlapping BAT windows");
   check(overlap_mmu.map_bat(0U,0x40020000ULL,0x60000ULL,bat_size,1U)==
         MemoryResult::PermissionDenied,
         "rejects overlapping BAT slot replacement without destroying old slot");
   const auto first_bat=overlap_mmu.translate(0x40001234ULL,Access::Read,overlap_ram);
   const auto adjacent_bat=overlap_mmu.translate(0x40021234ULL,Access::Read,overlap_ram);
   check(first_bat.result==MemoryResult::Ok &&
         first_bat.physical_address==0x21234ULL &&
         adjacent_bat.result==MemoryResult::Ok &&
         adjacent_bat.physical_address==0x41234ULL,
         "failed replacement preserves both original adjacent BAT mappings");
 }

 // Reprogramming an already-valid BAT slot must immediately replace
 // both its physical base and access mask; no previous translation may leak.
 {
   PhysicalMemory bat_ram(0x80000U);
   AddressSpace bat_reprogram;
   check(bat_reprogram.map_bat(0U,0x40000000ULL,0x20000ULL,
         AddressSpace::minimum_bat_size,3U)==MemoryResult::Ok,
         "installs initial BAT mapping for replacement test");
   const auto initial=bat_reprogram.translate(0x40001234ULL,Access::Write,bat_ram);
   check(initial.result==MemoryResult::Ok && initial.physical_address==0x21234ULL,
         "initial BAT translation resolves expected physical address");
   check(bat_reprogram.map_bat(0U,0x40000000ULL,0x40000ULL,
         AddressSpace::minimum_bat_size,1U)==MemoryResult::Ok,
         "reprograms existing BAT slot with new base and read-only access");
   const auto replaced=bat_reprogram.translate(0x40001234ULL,Access::Read,bat_ram);
   const auto denied_write=bat_reprogram.translate(0x40001234ULL,Access::Write,bat_ram);
   check(replaced.result==MemoryResult::Ok && replaced.physical_address==0x41234ULL &&
         denied_write.result==MemoryResult::PermissionDenied,
         "BAT replacement exposes new physical base and permissions immediately");
   bat_reprogram.unmap_bat(0U);
   check(bat_reprogram.translate(0x40001234ULL,Access::Read,bat_ram).result==
         MemoryResult::Unmapped,
         "unmapping replaced BAT removes its translation");
 }
 // Physical page permissions are checked on every access, even when the
 // virtual translation itself is served from a warm software TLB entry.
 {
   PhysicalMemory permission_ram(0x20000U);
   AddressSpace permission_mmu;
   check(permission_mmu.map_page(0x1000U,0x5000U,7U)==MemoryResult::Ok,
         "maps fully accessible virtual page for physical permission test");
   check(permission_mmu.translate(0x1234U,Access::Read,permission_ram).result==
         MemoryResult::Ok,
         "warms software TLB before physical permission changes");
   check(permission_ram.set_page_permissions(0x5000U,PhysicalMemory::page_size,
         static_cast<std::uint8_t>(Access::Read))==MemoryResult::Ok,
         "changes backing physical page to read-only");
   permission_mmu.reset_translation_cache_stats();
   const auto read_only_read=permission_mmu.translate(0x1234U,Access::Read,permission_ram);
   const auto read_only_write=permission_mmu.translate(0x1234U,Access::Write,permission_ram);
   const auto read_only_execute=permission_mmu.translate(0x1234U,Access::Execute,permission_ram);
   check(read_only_read.result==MemoryResult::Ok &&
         read_only_write.result==MemoryResult::PermissionDenied &&
         read_only_execute.result==MemoryResult::PermissionDenied &&
         permission_mmu.translation_cache_stats().hits>=3U,
         "warm TLB retains mapping but enforces newly restricted physical permissions");
   check(permission_ram.set_page_permissions(0x5000U,PhysicalMemory::page_size,
         static_cast<std::uint8_t>(Access::Read) |
         static_cast<std::uint8_t>(Access::Execute))==MemoryResult::Ok,
         "changes backing physical page to read-execute");
   const auto executable=permission_mmu.translate(0x1234U,Access::Execute,permission_ram);
   const auto no_write=permission_mmu.translate(0x1234U,Access::Write,permission_ram);
   check(executable.result==MemoryResult::Ok &&
         no_write.result==MemoryResult::PermissionDenied,
         "warm TLB observes physical execute grant and continued write denial");
   check(permission_ram.set_page_permissions(0x5000U,PhysicalMemory::page_size,0U)==
         MemoryResult::Ok,
         "removes all backing physical page permissions");
   check(permission_mmu.translate(0x1234U,Access::Read,permission_ram).result==
         MemoryResult::PermissionDenied &&
         permission_mmu.translate(0x1234U,Access::Execute,permission_ram).result==
         MemoryResult::PermissionDenied,
         "warm TLB cannot bypass physical PAGE_NOACCESS permissions");
 }
 // BAT translation must still consult live physical-page permissions
 // after the BAT mapping itself has been warmed.
 {
   PhysicalMemory bat_permission_ram(0x80000U);
   AddressSpace bat_permission_mmu;
   check(bat_permission_mmu.map_bat(0U,0x40000000ULL,0x20000ULL,
         AddressSpace::minimum_bat_size,7U)==MemoryResult::Ok,
         "installs read-write-execute BAT for backing permission test");
   const auto warmed_bat=bat_permission_mmu.translate(
         0x40001234ULL,Access::Read,bat_permission_ram);
   check(warmed_bat.result==MemoryResult::Ok &&
         warmed_bat.physical_address==0x21234ULL,
         "warms BAT translation before physical permission changes");
   check(bat_permission_ram.set_page_permissions(0x21000ULL,
         PhysicalMemory::page_size,static_cast<std::uint8_t>(Access::Read))==
         MemoryResult::Ok,
         "restricts BAT backing page to read-only");
   check(bat_permission_mmu.translate(0x40001234ULL,Access::Read,
         bat_permission_ram).result==MemoryResult::Ok &&
         bat_permission_mmu.translate(0x40001234ULL,Access::Write,
         bat_permission_ram).result==MemoryResult::PermissionDenied &&
         bat_permission_mmu.translate(0x40001234ULL,Access::Execute,
         bat_permission_ram).result==MemoryResult::PermissionDenied,
         "BAT access observes live read-only backing permissions");
   check(bat_permission_ram.set_page_permissions(0x21000ULL,
         PhysicalMemory::page_size,0U)==MemoryResult::Ok &&
         bat_permission_mmu.translate(0x40001234ULL,Access::Read,
         bat_permission_ram).result==MemoryResult::PermissionDenied,
         "BAT access observes live PAGE_NOACCESS backing permissions");
 }

 // A cross-page span must re-check BAT priority after leaving an ordinary
 // page. A shadow page-table entry at the BAT base must not leak through.
 {
   PhysicalMemory bat_boundary_ram(0x100000U);
   AddressSpace bat_boundary_mmu;
   check(bat_boundary_mmu.map_page(0x1F000U,0x5F000U,7U)==MemoryResult::Ok &&
         bat_boundary_mmu.map_page(0x20000U,0x60000U,7U)==MemoryResult::Ok,
         "maps ordinary pages on both sides of a BAT boundary");
   check(bat_boundary_mmu.map_bat(0U,0x20000U,0x40000U,
         AddressSpace::minimum_bat_size,1U)==MemoryResult::Ok,
         "installs read-only BAT beginning at the second page");
   const auto bat_page=bat_boundary_mmu.translate(0x20000U,Access::Read,
         bat_boundary_ram);
   check(bat_page.result==MemoryResult::Ok &&
         bat_page.physical_address==0x40000U,
         "single-page translation gives BAT precedence over shadow page mapping");
   const auto crossing_bat=bat_boundary_mmu.translate_range(0x1FFF8U,16U,
         Access::Read,bat_boundary_ram);
   check(crossing_bat.result==MemoryResult::Unmapped,
         "cross-page span cannot expose shadow page mapping across BAT boundary");
   check(bat_boundary_mmu.translate_range(0x1FFF8U,16U,Access::Write,
         bat_boundary_ram).result==MemoryResult::PermissionDenied,
         "cross-page span enforces BAT permissions when entering BAT window");
 }

 // A range crossing two contiguous guest/physical pages must honor the
 // permissions of the second physical page, not just the first one.
 {
   PhysicalMemory cross_ram(0x20000U);
   AddressSpace cross_mmu;
   check(cross_mmu.map_page(0x1000U,0x5000U,7U)==MemoryResult::Ok &&
         cross_mmu.map_page(0x2000U,0x6000U,7U)==MemoryResult::Ok,
         "maps adjacent virtual pages to adjacent physical pages");
   check(cross_mmu.translate(0x1FF8U,Access::Read,cross_ram).result==MemoryResult::Ok &&
         cross_mmu.translate(0x2000U,Access::Read,cross_ram).result==MemoryResult::Ok,
         "warms both page translations before cross-page permission checks");
   check(cross_ram.set_page_permissions(0x5000U,PhysicalMemory::page_size,7U)==
         MemoryResult::Ok &&
         cross_ram.set_page_permissions(0x6000U,PhysicalMemory::page_size,
           static_cast<std::uint8_t>(Access::Read))==MemoryResult::Ok,
         "makes second physical page read-only");
   check(cross_mmu.translate_range(0x1FF8U,16U,Access::Read,cross_ram).result==
         MemoryResult::Ok &&
         cross_mmu.translate_range(0x1FF8U,16U,Access::Write,cross_ram).result==
         MemoryResult::PermissionDenied &&
         cross_mmu.translate_range(0x1FF8U,16U,Access::Execute,cross_ram).result==
         MemoryResult::PermissionDenied,
         "cross-page range enforces read-only permissions on second physical page");
   check(cross_ram.set_page_permissions(0x6000U,PhysicalMemory::page_size,
         static_cast<std::uint8_t>(Access::Read) |
         static_cast<std::uint8_t>(Access::Execute))==MemoryResult::Ok,
         "grants read-execute access to second physical page");
   check(cross_mmu.translate_range(0x1FF8U,16U,Access::Execute,cross_ram).result==
         MemoryResult::Ok &&
         cross_mmu.translate_range(0x1FF8U,16U,Access::Write,cross_ram).result==
         MemoryResult::PermissionDenied,
         "cross-page execute sees second-page grant without allowing writes");
   check(cross_ram.set_page_permissions(0x6000U,PhysicalMemory::page_size,0U)==
         MemoryResult::Ok,
         "marks second physical page inaccessible");
   check(cross_mmu.translate_range(0x1FF8U,16U,Access::Read,cross_ram).result==
         MemoryResult::PermissionDenied &&
         cross_mmu.translate_range(0x1FF8U,16U,Access::Execute,cross_ram).result==
         MemoryResult::PermissionDenied,
         "cross-page range cannot bypass second-page PAGE_NOACCESS");
 }
 return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
