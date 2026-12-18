#include "onix360/kernel/kernel_runtime.hpp"
#include "onix360/machine/xenon_core.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>

namespace {
void service_increment(onix360::cpu::XenonThreadState& s) noexcept { ++s.gpr[3]; }
}
int main() {
 using namespace onix360;
 int failures=0;
 auto check=[&](bool ok,const char* msg){if(!ok){std::cerr<<"FAIL: "<<msg<<'\n';++failures;}};
 memory::PhysicalMemory ram(0x4000);
 kernel::KernelRuntime runtime;
 check(runtime.register_service(7,&service_increment),"registers host kernel service");
 check(!runtime.register_service(7,&service_increment),"rejects duplicate service identifiers");
 cpu::XenonThreadState dispatch_state;
 dispatch_state.gpr[0]=99;
 check(!runtime.dispatch(dispatch_state),"rejects unknown kernel service identifiers");
 check(!runtime.emit_trampoline("xboxkrnl.exe",43,8,0,ram),"rejects null trampoline address");
 check(!runtime.emit_trampoline("xboxkrnl.exe",43,8,0x3FFC,ram),"rejects trampoline that exceeds guest RAM");
 check(runtime.register_function_export("xboxkrnl.exe",42,8,0x200,
       &service_increment,ram),"registers handler and guest export atomically");
 check(runtime.register_function_export("xboxkrnl.exe",43,9,0x240,
       &service_increment,ram),"registers second handler and guest export atomically");
 check(!runtime.register_function_export("xboxkrnl.exe",44,7,0x280,
       &service_increment,ram),"rejects duplicate service without advertising export");
 check(runtime.emit_trampoline("xboxkrnl.exe",44,10,0x280,ram),
       "allows independent development trampoline registration");
 check(!runtime.register_function_export("xboxkrnl.exe",42,11,0x300,
       &service_increment,ram),"rejects duplicate export before committing service");
 check(!runtime.emit_trampoline("XBOXKRNL.EXE",42,7,0x300,ram),"rejects duplicate export before writing trampoline");
 std::array<std::uint8_t,12> untouched{};
 check(ram.read(0x300,untouched)==memory::MemoryResult::Ok &&
       std::all_of(untouched.begin(),untouched.end(),[](std::uint8_t b){return b==0;}),
       "duplicate trampoline rejection leaves guest memory unchanged");
 const std::array<kernel::XexImport,1> imports{{{"xboxkrnl.exe",42,0x1200,kernel::ImportKind::Function,0x1000}}};
 check(runtime.resolve_imports(imports,ram)==kernel::ImportResolveError::None,"resolves function import to registered handler");
 std::array<std::uint8_t,4> descriptor{};
 check(ram.read(0x1000,descriptor)==memory::MemoryResult::Ok &&
       descriptor==std::array<std::uint8_t,4>{0xDE,0xAD,0xC0,0xDE},
       "writes reverse-engineered function descriptor marker");
 std::array<std::uint8_t,16> thunk{};
 check(ram.read(0x1200,thunk)==memory::MemoryResult::Ok &&
       thunk[0]==0x44 && thunk[1]==0 && thunk[2]==0 && thunk[3]==0x42 &&
       thunk[4]==0x4E && thunk[5]==0x80 && thunk[6]==0 && thunk[7]==0x20,
       "writes sc 2 kernel dispatch thunk followed by blr");
 machine::XenonCore core;
 core.kernel_runtime=&runtime;
 core.state.reset(0x1200);
 core.state.gpr[3]=10;
 core.state.lr=0x3000;
 check(core.step(ram)==machine::RunResult::Executed && core.state.gpr[3]==11 &&
       core.state.pc==0x1204,
       "SC 2 dispatches host service using the guest thunk address");
 check(core.step(ram)==machine::RunResult::Executed && core.state.pc==0x3000,
       "kernel import thunk BLR returns to guest caller through LR");
 // Event wait blocks the current guest thread; signaling makes it ready again.
 cpu::XenonThreadState waiter{}, worker{}, live{};
 waiter.reset(0x500); worker.reset(0x600);
 const auto waiter_id=runtime.create_guest_thread(waiter,10);
 const auto worker_id=runtime.create_guest_thread(worker,10);
 const auto event_id=runtime.create_guest_event(true,false);
 check(waiter_id && worker_id && event_id,"creates guest threads and a manual-reset event");
 check(runtime.schedule_guest_thread(live) && live.pc==0x500,
       "starts first guest thread for synchronization test");
 check(runtime.wait_guest_event(*event_id,live)==kernel::WaitResult::Blocked &&
       live.pc==0x600,"event wait blocks current guest and schedules worker");
 check(runtime.set_guest_event(*event_id),"event signal releases queued guest waiter");
 check(runtime.terminate_guest_thread(live) && live.pc==0x500,
       "worker termination resumes event waiter");
 check(runtime.thread_scheduler().current_id()==waiter_id,
       "event waiter becomes current after signal");
 const auto sem_id=runtime.create_guest_semaphore(0,2);
 check(sem_id && runtime.wait_guest_semaphore(*sem_id,live)==kernel::WaitResult::Blocked,
       "semaphore wait queues current guest thread");
 const auto kernel_snapshot = runtime.capture_snapshot();
 check(kernel_snapshot.synchronization.semaphores.size()==1 &&
       kernel_snapshot.synchronization.semaphores[0].waiters.size()==1,
       "kernel snapshot preserves blocked semaphore waiter");
 kernel::KernelRuntime restored_runtime;
 check(restored_runtime.restore_snapshot(kernel_snapshot),
       "restores scheduler and synchronization as one kernel snapshot");
 check(restored_runtime.release_guest_semaphore(*sem_id) &&
       restored_runtime.thread_scheduler().find(*waiter_id) &&
       restored_runtime.thread_scheduler().find(*waiter_id)->status==
           kernel::ThreadStatus::Ready,
       "restored semaphore releases its blocked guest thread");
 auto invalid_kernel_snapshot = kernel_snapshot;
 invalid_kernel_snapshot.synchronization.semaphores[0].waiters[0]=0xFFFFFFFEU;
 const auto runtime_before_invalid = restored_runtime.capture_snapshot();
 check(!restored_runtime.restore_snapshot(invalid_kernel_snapshot),
       "rejects kernel snapshot whose waiter has no blocked guest thread");
 check(restored_runtime.thread_scheduler().thread_count()==
           runtime_before_invalid.threads.threads.size(),
       "invalid kernel snapshot leaves scheduler unchanged");
 const std::array<std::uint8_t,4> guest_file_data{0xDE,0xAD,0xBE,0xEF};
 // ExAllocatePoolWithTag is registered separately and consumes the guest
 // POOL_TYPE/size/tag argument registers without invoking a real XEX.
 kernel::KernelHeap heap(ram,0x3000,0x1000);
 check(runtime.register_kernel_heap_exports(heap,20,21,0x400,0x440,ram),
       "registers bounded guest heap exports");
 check(runtime.register_kernel_heap_tagged_export(heap,22,0x480,ram),
       "registers ExAllocatePoolWithTag from verified metadata");
 cpu::XenonThreadState tagged_alloc{};
 tagged_alloc.gpr[0]=22; tagged_alloc.gpr[3]=0; tagged_alloc.gpr[4]=96;
 tagged_alloc.gpr[5]=0x54455354;
 check(runtime.dispatch(tagged_alloc) && tagged_alloc.gpr[3]>=0x3000 &&
       tagged_alloc.gpr[3]<0x4000 && heap.allocation_count()==1,
       "tagged pool allocation returns bounded guest address");
 cpu::XenonThreadState aligned_pool{};
 aligned_pool.gpr[0]=22; aligned_pool.gpr[3]=4; aligned_pool.gpr[4]=64;
 check(runtime.dispatch(aligned_pool) && aligned_pool.gpr[3]!=0 &&
       (aligned_pool.gpr[3] % 128U)==0U && heap.allocation_count()==2,
       "cache-aligned Xbox pool variant returns a 128-byte aligned allocation");
 cpu::XenonThreadState aligned_free{};
 aligned_free.gpr[0]=21; aligned_free.gpr[3]=aligned_pool.gpr[3];
 check(runtime.dispatch(aligned_free) && heap.allocation_count()==1,
       "frees cache-aligned pool allocation through ExFreePool");
 cpu::XenonThreadState unsupported_pool{};
 unsupported_pool.gpr[0]=22; unsupported_pool.gpr[3]=2; unsupported_pool.gpr[4]=32;
 check(runtime.dispatch(unsupported_pool) && unsupported_pool.gpr[3]==0 &&
       heap.allocation_count()==1,
       "rejects contiguous pool class until its physical guarantees are implemented");
 cpu::XenonThreadState bad_pool{};
 bad_pool.gpr[0]=22; bad_pool.gpr[3]=3; bad_pool.gpr[4]=96;
 check(runtime.dispatch(bad_pool) && bad_pool.gpr[3]==0 &&
       heap.allocation_count()==1,
       "rejects reserved Xbox pool type");
 const auto tag_stats=runtime.pool_tag_statistics(0x54455354);
 check(tag_stats.live_allocations==1 && tag_stats.live_bytes==96,
       "tracks live tagged allocation count and bytes");
 cpu::XenonThreadState tagged_free{};
 tagged_free.gpr[0]=21; tagged_free.gpr[3]=tagged_alloc.gpr[3];
 check(runtime.dispatch(tagged_free) &&
       runtime.pool_tag_statistics(0x54455354).live_allocations==0 &&
       heap.validate(),
       "ExFreePool removes tag accounting and restores heap integrity");
 check(runtime.guest_file_system().mount_file("content/default.xex",guest_file_data),
       "kernel runtime mounts frontend-provided guest content");
 // Exercise the guest NT file-write ABI through a real SC 2 thunk.
 memory::PhysicalMemory file_ram(0x10000);
 memory::AddressSpace file_as;
 check(file_as.map_page(0x1000,0x1000,7U)==memory::MemoryResult::Ok &&
       file_as.map_page(0x2000,0x2000,7U)==memory::MemoryResult::Ok,
       "maps guest code and data pages for file-write service");
 kernel::KernelHeap file_heap(file_ram,0x3000,0x1000);
 kernel::KernelRuntime file_runtime;
 check(file_runtime.register_kernel_thread_exports(
       file_heap,40,41,0x1100,0x1200,file_ram,file_as),
       "binds guest memory context through kernel thread exports");
 check(file_runtime.register_guest_file_exports(42,0x1300,file_ram),
       "registers NtClose/NtOpenFile/NtQueryInformationFile/NtReadFile/NtWriteFile");
 const std::array<std::uint8_t,4> original_file{0x10,0x20,0x30,0x40};
 check(file_runtime.guest_file_system().mount_file("content/save.bin",original_file),
       "mounts writable save content");
 const auto write_handle=file_runtime.guest_file_system().open(
       "content/save.bin",storage::GuestFileMode::ReadWrite);
 const std::array<std::uint8_t,3> payload{0xAA,0xBB,0xCC};
 check(write_handle && file_ram.write(0x2100,payload)==memory::MemoryResult::Ok,
       "prepares guest write buffer and file handle");
 cpu::XenonThreadState write_state{};
 write_state.gpr[0]=46; // first_service + 4 => NtWriteFile
 write_state.gpr[3]=*write_handle;
 write_state.gpr[7]=0x2000; // IO_STATUS_BLOCK
 write_state.gpr[8]=0x2100; // Buffer
 write_state.gpr[9]=payload.size();
 write_state.gpr[10]=0; // use synchronous file cursor
 check(file_runtime.dispatch(write_state) && write_state.gpr[3]==0,
       "NtWriteFile writes guest buffer through registered kernel service");
 std::array<std::uint8_t,8> write_iosb{};
 check(file_ram.read(0x2000,write_iosb)==memory::MemoryResult::Ok &&
       write_iosb==std::array<std::uint8_t,8>{0,0,0,0,0,0,0,3},
       "NtWriteFile reports success and exact byte count in IO_STATUS_BLOCK");
 check(file_runtime.guest_file_system().seek(*write_handle,0,
       storage::GuestSeekOrigin::Begin),"rewinds written file for verification");
 std::array<std::uint8_t,4> written_file{};
 const auto written_count=file_runtime.guest_file_system().read(*write_handle,written_file);
 check(written_count && *written_count==4 &&
       written_file==std::array<std::uint8_t,4>{0xAA,0xBB,0xCC,0x40},
       "NtWriteFile overwrites bytes without truncating remaining file content");
 const auto guest_file=runtime.guest_file_system().open("CONTENT/DEFAULT.XEX");
 std::array<std::uint8_t,4> guest_file_read{};
 const auto guest_read=guest_file ? runtime.guest_file_system().read(*guest_file,guest_file_read)
                                  : std::nullopt;
 check(guest_read && *guest_read==4 && guest_file_read==guest_file_data,
       "kernel runtime exposes bounded guest file reads");
 return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
