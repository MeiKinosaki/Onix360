#include "onix360/cpu/vmx.hpp"
#include <bit>
#include <cstdlib>
#include <iostream>
int main() {
 using namespace onix360::cpu;
 XenonThreadState s; s.reset();
 int failures=0;
 auto check=[&](bool ok,const char* msg){if(!ok){std::cerr<<"FAIL: "<<msg<<'\n';++failures;}};
 check(s.vr.size()==128,"state contains 128 VMX registers");
 check(sizeof(s.vr[0])==16,"each VMX register is 128 bits");
 s.vr[0].lane={1U,2U,0xFFFFFFFFU,8U};
 s.vr[1].lane={4U,3U,1U,2U};
 auto x=vmx::bit_xor(s.vr[0],s.vr[1]);
 check(x.lane[0]==5U && x.lane[1]==1U,"vector XOR");
 auto a=vmx::add_u32(s.vr[0],s.vr[1]);
 check(a.lane[0]==5U && a.lane[2]==0U,"vector add wraps modulo 32 bits");
 s.vr[2].lane={std::bit_cast<std::uint32_t>(1.5F),std::bit_cast<std::uint32_t>(2.0F),std::bit_cast<std::uint32_t>(-1.0F),std::bit_cast<std::uint32_t>(4.0F)};
 s.vr[3].lane={std::bit_cast<std::uint32_t>(2.5F),std::bit_cast<std::uint32_t>(3.0F),std::bit_cast<std::uint32_t>(5.0F),std::bit_cast<std::uint32_t>(0.5F)};
 auto vf=vmx::add_f32(s.vr[2],s.vr[3]);
 check(std::bit_cast<float>(vf.lane[0])==4.0F && std::bit_cast<float>(vf.lane[3])==4.5F,"VMX vector float add");
 auto vm=vmx::mul_f32(s.vr[2],s.vr[3]);
 check(std::bit_cast<float>(vm.lane[0])==3.75F && std::bit_cast<float>(vm.lane[2])==-5.0F,"VMX vector float multiply");
 auto m=vmx::max_s32(s.vr[0],s.vr[1]);
 check(m.lane[0]==4U && m.lane[1]==3U,"signed vector maximum");
 auto min_signed_words=vmx::min_s32(s.vr[0],s.vr[1]);
 check(min_signed_words.lane[0]==1U && min_signed_words.lane[1]==2U &&
       min_signed_words.lane[2]==0xFFFFFFFFU && min_signed_words.lane[3]==2U,
       "signed vector word minimum");
 auto min_unsigned_words=vmx::min_u32(s.vr[0],s.vr[1]);
 check(min_unsigned_words.lane[0]==1U && min_unsigned_words.lane[1]==2U &&
       min_unsigned_words.lane[2]==1U && min_unsigned_words.lane[3]==2U,
       "unsigned vector word minimum");
 auto ac=vmx::bit_andc(s.vr[0],s.vr[1]);
 check(ac.lane[0]==1U && ac.lane[1]==0U,"VMX AND-complement");
 auto no=vmx::bit_nor(s.vr[0],s.vr[1]);
 check(no.lane[0]==~5U,"VMX NOR");
 s.vr[4].lane={0xFF00FF00U,0x01020304U,0x00000000U,0xFFFFFFFFU};
 s.vr[5].lane={0x01010101U,0x01010101U,0xFFFFFFFFU,0x01010101U};
 auto bytes=vmx::add_u8(s.vr[4],s.vr[5]);
 check(bytes.lane[0]==0x00010001U && bytes.lane[1]==0x02030405U,
       "VMX unsigned byte addition wraps each byte lane");
 s.vr[6].lane={0x000100FFU,0x807F0102U,0xFFFFFFFFU,0x00000000U};
 s.vr[7].lane={0x00020001U,0x01020304U,0x01010101U,0xFFFFFFFFU};
 auto byte_sub=vmx::sub_u8(s.vr[6],s.vr[7]);
 check(byte_sub.lane[0]==0x00FF00FEU && byte_sub.lane[1]==0x7F7DFEFEU,
       "VMX unsigned byte subtraction wraps independently per byte");
 auto byte_max=vmx::max_u8(s.vr[6],s.vr[7]);
 check(byte_max.lane[0]==0x000200FFU && byte_max.lane[1]==0x807F0304U &&
       byte_max.lane[2]==0xFFFFFFFFU && byte_max.lane[3]==0xFFFFFFFFU,
       "VMX unsigned byte maximum compares each byte independently");
 auto byte_add_sat=vmx::add_sat_u8(s.vr[6],s.vr[7]);
 check(byte_add_sat.lane[0]==0x000300FFU && byte_add_sat.lane[1]==0x81810406U &&
       byte_add_sat.lane[2]==0xFFFFFFFFU && byte_add_sat.lane[3]==0xFFFFFFFFU,
       "VMX unsigned byte saturating add clamps each byte at 255");
 auto byte_sub_sat=vmx::sub_sat_u8(s.vr[6],s.vr[7]);
 check(byte_sub_sat.lane[0]==0x000000FEU && byte_sub_sat.lane[1]==0x7F7D0000U &&
       byte_sub_sat.lane[2]==0xFEFEFEFEU && byte_sub_sat.lane[3]==0x00000000U,
       "VMX unsigned byte saturating subtract clamps each byte at zero");
 s.vr[8].lane={0x7F80FE01U,0x80807F01U,0x01020304U,0xFFFFFFFFU};
 s.vr[9].lane={0x0101FFFEU,0xFF0181FFU,0x01010101U,0x00000001U};
 auto signed_add_sat=vmx::add_sat_s8(s.vr[8],s.vr[9]);
 check(signed_add_sat.lane[0]==0x7F81FDFFU &&
       signed_add_sat.lane[1]==0x80810000U,
       "VMX signed byte saturating add clamps to signed 8-bit range");
 auto signed_sub_sat=vmx::sub_sat_s8(s.vr[8],s.vr[9]);
 check(signed_sub_sat.lane[0]==0x7E80FF03U &&
       signed_sub_sat.lane[1]==0x81807F02U,
       "VMX signed byte saturating subtract clamps to signed 8-bit range");
 auto signed_max=vmx::max_s8(s.vr[8],s.vr[9]);
 check(signed_max.lane[0]==0x7F01FF01U &&
       signed_max.lane[1]==0xFF017F01U,
       "VMX signed byte maximum compares signed lanes independently");
 auto signed_min=vmx::min_s8(s.vr[8],s.vr[9]);
 check(signed_min.lane[0]==0x0180FEFEU &&
       signed_min.lane[1]==0x808081FFU,
       "VMX signed byte minimum compares signed lanes independently");
 auto unsigned_min=vmx::min_u8(s.vr[8],s.vr[9]);
 check(unsigned_min.lane[0]==0x0101FE01U &&
       unsigned_min.lane[1]==0x80017F01U,
       "VMX unsigned byte minimum compares unsigned lanes independently");



 // Unsigned word maximum must compare the full 32-bit values, not signed lanes.
 s.vr[10].lane={0xFFFFFFFFU,0x80000000U,0x00000001U,0x7FFFFFFFU};
 s.vr[11].lane={0x7FFFFFFFU,0xFFFFFFFFU,0x00000002U,0x80000000U};
 auto unsigned_word_max=vmx::max_u32(s.vr[10],s.vr[11]);
 check(unsigned_word_max.lane[0]==0xFFFFFFFFU &&
       unsigned_word_max.lane[1]==0xFFFFFFFFU &&
       unsigned_word_max.lane[2]==0x00000002U &&
       unsigned_word_max.lane[3]==0x80000000U,
       "VMX unsigned word maximum compares lanes as uint32");
 auto signed_word_max=vmx::max_s32(s.vr[10],s.vr[11]);
 check(signed_word_max.lane[0]==0x7FFFFFFFU &&
       signed_word_max.lane[1]==0xFFFFFFFFU &&
       signed_word_max.lane[2]==0x00000002U &&
       signed_word_max.lane[3]==0x7FFFFFFFU,
       "VMX signed word maximum handles signed boundary values");

 // Cross-check all signed and unsigned word min/max operations with the same
 // boundary vectors. These values distinguish signed from unsigned ordering.
 s.vr[12].lane={0xFFFFFFFFU,0x80000000U,0x7FFFFFFFU,0x00000000U};
 s.vr[13].lane={0x7FFFFFFFU,0xFFFFFFFFU,0x80000000U,0xFFFFFFFFU};
 const auto boundary_min_s=vmx::min_s32(s.vr[12],s.vr[13]);
 const auto boundary_max_s=vmx::max_s32(s.vr[12],s.vr[13]);
 const auto boundary_min_u=vmx::min_u32(s.vr[12],s.vr[13]);
 const auto boundary_max_u=vmx::max_u32(s.vr[12],s.vr[13]);
 check(boundary_min_s.lane[0]==0xFFFFFFFFU && boundary_min_s.lane[1]==0x80000000U &&
       boundary_min_s.lane[2]==0x80000000U && boundary_min_s.lane[3]==0xFFFFFFFFU,
       "signed word minimum orders INT_MIN, -1, zero and INT_MAX correctly");
 check(boundary_max_s.lane[0]==0x7FFFFFFFU && boundary_max_s.lane[1]==0xFFFFFFFFU &&
       boundary_max_s.lane[2]==0x7FFFFFFFU && boundary_max_s.lane[3]==0x00000000U,
       "signed word maximum orders INT_MIN, -1, zero and INT_MAX correctly");
 check(boundary_min_u.lane[0]==0x7FFFFFFFU && boundary_min_u.lane[1]==0x80000000U &&
       boundary_min_u.lane[2]==0x7FFFFFFFU && boundary_min_u.lane[3]==0x00000000U,
       "unsigned word minimum compares full uint32 boundary values");
 check(boundary_max_u.lane[0]==0xFFFFFFFFU && boundary_max_u.lane[1]==0xFFFFFFFFU &&
       boundary_max_u.lane[2]==0x80000000U && boundary_max_u.lane[3]==0xFFFFFFFFU,
       "unsigned word maximum compares full uint32 boundary values");


 // 16-bit VMX lanes: exercise signed/unsigned ordering and independent wrap.
 s.vr[14].lane={0x7FFF8000U,0xFFFF0001U,0x80007FFFU,0x1234FEDCU};
 s.vr[15].lane={0x0001FFFFU,0x0001FFFFU,0x7FFF8000U,0xFEDC1234U};
 const auto half_add=vmx::add_u16(s.vr[14],s.vr[15]);
 check(half_add.lane[0]==0x80007FFFU && half_add.lane[1]==0x00000000U,
       "VMX halfword addition wraps each 16-bit lane independently");
 const auto half_sub=vmx::sub_u16(s.vr[14],s.vr[15]);
 check(half_sub.lane[0]==0x7FFE8001U && half_sub.lane[1]==0xFFFE0002U,
       "VMX halfword subtraction wraps each 16-bit lane independently");
 const auto half_min_s=vmx::min_s16(s.vr[14],s.vr[15]);
 const auto half_max_s=vmx::max_s16(s.vr[14],s.vr[15]);
 check(half_min_s.lane[0]==0x00018000U && half_min_s.lane[1]==0xFFFFFFFFU &&
       half_min_s.lane[2]==0x80008000U && half_min_s.lane[3]==0xFEDCFEDCU,
       "VMX signed halfword minimum handles signed boundaries");
 check(half_max_s.lane[0]==0x7FFFFFFFU && half_max_s.lane[1]==0x00010001U &&
       half_max_s.lane[2]==0x7FFF7FFFU && half_max_s.lane[3]==0x12341234U,
       "VMX signed halfword maximum handles signed boundaries");
 const auto half_min_u=vmx::min_u16(s.vr[14],s.vr[15]);
 const auto half_max_u=vmx::max_u16(s.vr[14],s.vr[15]);
 check(half_min_u.lane[0]==0x00018000U && half_min_u.lane[1]==0x00010001U &&
       half_min_u.lane[2]==0x7FFF7FFFU && half_min_u.lane[3]==0x12341234U,
       "VMX unsigned halfword minimum compares uint16 lanes");
 check(half_max_u.lane[0]==0x7FFFFFFFU && half_max_u.lane[1]==0xFFFFFFFFU &&
       half_max_u.lane[2]==0x80008000U && half_max_u.lane[3]==0xFEDCFEDCU,
       "VMX unsigned halfword maximum compares uint16 lanes");

 s.set_fpscr_exception(0x10U);
 check((s.fpscr&0x10U)!=0,"FPSCR exception flag can be set");
 s.clear_fpscr_exceptions();
 check((s.fpscr&0x10U)==0,"FPSCR exception flags can be cleared");
 return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
