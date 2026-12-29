#include "onix360/disc/iso_image.hpp"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
namespace {
int failures=0;
void check(bool ok,const char* message){if(!ok){std::cerr<<"FAIL: "<<message<<'\n';++failures;}}
void put_le16(std::array<unsigned char,onix360::disc::IsoImage::kSectorSize>& b,std::size_t p,std::uint16_t v){b[p]=static_cast<unsigned char>(v);b[p+1]=static_cast<unsigned char>(v>>8);}
void put_le32(std::array<unsigned char,onix360::disc::IsoImage::kSectorSize>& b,std::size_t p,std::uint32_t v){for(unsigned i=0;i<4;++i)b[p+i]=static_cast<unsigned char>(v>>(8*i));}
}
int main(){
 using onix360::disc::IsoImage;
 const std::string path="onix360_test_disc.iso";
 {
  std::ofstream out(path,std::ios::binary); std::array<unsigned char,IsoImage::kSectorSize> sector{};
  for(unsigned i=0;i<37;++i){
   sector.fill(0);
   if(i==IsoImage::kVolumeDescriptorSector){
    for(std::size_t j=0;j<IsoImage::kXdvdfsMagic.size();++j)sector[j]=static_cast<unsigned char>(IsoImage::kXdvdfsMagic[j]);
    put_le32(sector,20,33); put_le32(sector,24,2048);
   }else if(i==33){
    put_le16(sector,0,0xFFFF); put_le16(sector,2,8); put_le32(sector,4,34); put_le32(sector,8,16);
    const std::string name="default.xex"; sector[13]=static_cast<unsigned char>(name.size());
    std::copy(name.begin(),name.end(),sector.begin()+14);
    put_le16(sector,32,0xFFFF); put_le16(sector,34,0xFFFF); put_le32(sector,36,35); put_le32(sector,40,2048); sector[44]=IsoImage::kDirectoryAttribute;
    const std::string folder="Content"; sector[45]=static_cast<unsigned char>(folder.size());
    std::copy(folder.begin(),folder.end(),sector.begin()+46);
   }else if(i==34){
    sector[0]='X'; sector[1]='E'; sector[2]='X'; sector[3]='2';
   }else if(i==35){
    put_le16(sector,0,0xFFFF); put_le16(sector,2,0xFFFF); put_le32(sector,4,36); put_le32(sector,8,16);
    const std::string name="default.xex"; sector[13]=static_cast<unsigned char>(name.size());
    std::copy(name.begin(),name.end(),sector.begin()+14);
   }else if(i==36){sector[0]='N';sector[1]='E';sector[2]='S';sector[3]='T';
   }
   out.write(reinterpret_cast<const char*>(sector.data()),sector.size());
  }
 }
 IsoImage image;
 check(image.open(path),"recognizes synthetic XDVDFS descriptor");
 check(image.is_open(),"image remains open after validation");
 check(image.root_sector()==33,"reads root directory sector");
 check(image.root_size()==2048,"reads root directory size");
 onix360::disc::XdvdfsFileEntry executable;
 check(image.find_root_file("DEFAULT.XEX",executable),"finds default.xex case-insensitively");
 onix360::disc::XdvdfsFileEntry nested;
 check(image.find_file("Content/DEFAULT.XEX",nested),"resolves nested XDVDFS paths case-insensitively");
 check(nested.first_sector==36&&nested.size==16,"reads nested executable extent");
 std::array<std::uint8_t,4> nested_magic{};
 check(image.read_file_range(nested,0,nested_magic.data(),nested_magic.size())&&nested_magic[0]=='N',"reads nested executable on demand");
 check(executable.first_sector==34&&executable.size==16,"reads executable extent");
 check(!executable.is_directory,"identifies executable as a file");
 std::array<std::uint8_t,4> xex_magic{};
 check(image.read_file_range(executable,0,xex_magic.data(),xex_magic.size()),"reads executable header range");
 check(xex_magic[0]=='X'&&xex_magic[1]=='E'&&xex_magic[2]=='X'&&xex_magic[3]=='2',"reads XEX2 header signature");
 check(!image.read_file_range(executable,15,xex_magic.data(),2),"rejects reads beyond file extent");
 std::array<std::uint8_t,IsoImage::kSectorSize> data{};
 check(image.read_sector(32,data.data(),data.size()),"reads sector on demand");
 image.close(); check(!image.is_open(),"close releases image"); std::remove(path.c_str());
 const std::string invalid="onix360_invalid_disc.iso";
 {std::ofstream out(invalid,std::ios::binary);std::array<char,34*2048> zeros{};out.write(zeros.data(),zeros.size());}
 check(!image.open(invalid),"rejects image without XDVDFS magic");
 check(!image.error().empty(),"reports validation error"); std::remove(invalid.c_str());

 // Sparse XDVDFS fixture places its root directory and file beyond 4 GiB.
 const std::string large_path="onix360_sparse_large_disc.iso";
 constexpr std::uint32_t large_root_sector=0x00200001U;
 constexpr std::uint32_t large_file_sector=large_root_sector+1U;
 {
  std::ofstream out(large_path,std::ios::binary);
  std::array<unsigned char,IsoImage::kSectorSize> sector{};
  for(std::size_t i=0;i<IsoImage::kXdvdfsMagic.size();++i) sector[i]=static_cast<unsigned char>(IsoImage::kXdvdfsMagic[i]);
  put_le32(sector,20,large_root_sector); put_le32(sector,24,IsoImage::kSectorSize);
  out.seekp(static_cast<std::streamoff>(IsoImage::kVolumeDescriptorSector)*IsoImage::kSectorSize);
  out.write(reinterpret_cast<const char*>(sector.data()),sector.size());
  sector.fill(0); put_le16(sector,0,0xFFFF); put_le16(sector,2,0xFFFF);
  put_le32(sector,4,large_file_sector); put_le32(sector,8,4);
  const std::string large_name="large.bin"; sector[13]=static_cast<unsigned char>(large_name.size());
  std::copy(large_name.begin(),large_name.end(),sector.begin()+14);
  out.seekp(static_cast<std::streamoff>(large_root_sector)*IsoImage::kSectorSize);
  out.write(reinterpret_cast<const char*>(sector.data()),sector.size());
  sector.fill(0x5A);
  out.seekp(static_cast<std::streamoff>(large_file_sector)*IsoImage::kSectorSize);
  out.write(reinterpret_cast<const char*>(sector.data()),sector.size());
 }
 IsoImage large_image;
 check(large_image.open(large_path),"opens sparse XDVDFS image larger than 4 GiB");
 onix360::disc::XdvdfsFileEntry large_entry;
 check(large_image.find_file("large.bin",large_entry),"finds file whose extent starts beyond 4 GiB");
 std::array<std::uint8_t,4> large_bytes{};
 check(large_image.read_file_range(large_entry,0,large_bytes.data(),large_bytes.size()),
       "reads file range beyond 4 GiB using 64-bit seek");
 check(large_bytes[0]==0x5A&&large_bytes[3]==0x5A,"large-offset read returns expected bytes");
 large_image.close(); std::remove(large_path.c_str());
 return failures==0?EXIT_SUCCESS:EXIT_FAILURE;
}
