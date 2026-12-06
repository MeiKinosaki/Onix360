#include "onix360/xbox/original_xbox_media.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
namespace {
int failures=0;
void check(bool ok,const char* what){if(!ok){std::cerr<<"FAIL: "<<what<<'\n';++failures;}}
void be32(std::array<unsigned char,0x178>& h,std::size_t p,std::uint32_t v){h[p]=static_cast<unsigned char>(v>>24);h[p+1]=static_cast<unsigned char>(v>>16);h[p+2]=static_cast<unsigned char>(v>>8);h[p+3]=static_cast<unsigned char>(v);}
}
int main(){
 using namespace onix360::xbox;
 const char* path="onix360_test_header.xbe";
 std::array<unsigned char,0x178> h{}; h[0]='X';h[1]='B';h[2]='E';h[3]='H';
 be32(h,0x104,0x00010000);be32(h,0x108,0x178);be32(h,0x10C,0x1000);
 {std::ofstream f(path,std::ios::binary);f.write(reinterpret_cast<const char*>(h.data()),h.size());}
 MediaInfo info{};
 check(OriginalXboxMedia::inspect_xbe(path,info),"recognizes bounded XBEH header");
 check(info.platform==Platform::OriginalXbox&&info.kind==MediaKind::XbeExecutable,"classifies XBE as original Xbox");
 check(info.detail.find("not loaded")!=std::string::npos,"does not claim executable loading");
 std::remove(path);
 const char* bad="onix360_invalid_header.xbe";
 {std::ofstream f(bad,std::ios::binary);std::array<char,64> zeros{};f.write(zeros.data(),zeros.size());}
 check(!OriginalXboxMedia::inspect_xbe(bad,info),"rejects truncated/invalid XBE");
 std::remove(bad);
 check(OriginalXboxMedia::detect("sample.xex").platform==Platform::Xbox360,"classifies XEX extension as Xbox 360 candidate");
 check(OriginalXboxMedia::detect("unknown.bin").platform==Platform::Unknown,"rejects unknown media extension");
 return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
