#pragma once
#include <cctype>
#include <cstdint>
#include <fstream>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
namespace onix360::disc {
struct XdvdfsFileEntry { std::string name; std::uint32_t first_sector{0}; std::uint32_t size{0}; bool is_directory{false}; };
class IsoImage {
public:
 static constexpr std::uint32_t kSectorSize=2048, kVolumeDescriptorSector=32;
 static constexpr std::string_view kXdvdfsMagic="MICROSOFT*XBOX*MEDIA";
 static constexpr std::uint8_t kDirectoryAttribute=0x10;
 bool open(const std::string& path) {
  close(); file_.open(path,std::ios::binary); if(!file_) return fail("unable to open ISO image");
  file_.seekg(0,std::ios::end); auto end=file_.tellg();
  if(end<0||static_cast<std::uint64_t>(end)<(kVolumeDescriptorSector+1ULL)*kSectorSize) return fail("image too small for XDVDFS descriptor");
  image_size_=static_cast<std::uint64_t>(end); std::uint8_t d[kSectorSize]{};
  if(!read_sector(kVolumeDescriptorSector,d,sizeof(d))) return fail("unable to read volume descriptor");
  for(std::size_t i=0;i<kXdvdfsMagic.size();++i) if(d[i]!=static_cast<std::uint8_t>(kXdvdfsMagic[i])) return fail("XDVDFS magic not found");
  root_sector_=le32(d+20); root_size_=le32(d+24);
  if(!root_size_||!range_valid(root_sector_,root_size_)) return fail("invalid XDVDFS root extent");
  error_.clear(); return true;
 }
 void close() noexcept { if(file_.is_open()) file_.close(); image_size_=0; root_sector_=root_size_=0; error_.clear(); }
 bool is_open() const noexcept { return file_.is_open()&&error_.empty(); }
 std::uint32_t root_sector() const noexcept { return root_sector_; }
 std::uint32_t root_size() const noexcept { return root_size_; }
 const std::string& error() const noexcept { return error_; }
 bool read_sector(std::uint32_t s,std::uint8_t* out,std::size_t n) {
  if(!file_.is_open()||!out||n!=kSectorSize) return false;
  const std::uint64_t off=static_cast<std::uint64_t>(s)*kSectorSize;
  return read_at(off,out,n);
 }
 // Reads a bounded portion of a file without loading the whole ISO or file.
 bool read_file_range(const XdvdfsFileEntry& entry,std::uint32_t offset,std::uint8_t* output,std::size_t count) {
  if(!is_open()||entry.is_directory||(!output&&count)||offset>entry.size||count>entry.size-offset) return false;
  const std::uint64_t base=static_cast<std::uint64_t>(entry.first_sector)*kSectorSize;
  if(offset>std::numeric_limits<std::uint64_t>::max()-base) return false;
  return read_at(base+offset,output,count);
 }
 // Root-only compatibility helper. Full relative paths should use find_file().
 bool find_root_file(std::string_view wanted,XdvdfsFileEntry& result) {
  return find_in_directory(root_sector_,root_size_,wanted,result);
 }
 // Resolves a path such as "Content/default.xex" by traversing each
 // directory's own offset-linked XDVDFS entry tree.
 bool find_file(std::string_view relative_path,XdvdfsFileEntry& result) {
  if(!is_open()||relative_path.empty()||relative_path.size()>1024U) return false;
  std::vector<std::string_view> parts;
  std::size_t begin=0;
  while(begin<relative_path.size()) {
   while(begin<relative_path.size()&&(relative_path[begin]=='/'||relative_path[begin]=='\\')) ++begin;
   if(begin==relative_path.size()) break;
   auto end=relative_path.find_first_of("/\\",begin);
   if(end==std::string_view::npos) end=relative_path.size();
   auto part=relative_path.substr(begin,end-begin);
   if(part.empty()||part=="."||part=="..") return fail("invalid XDVDFS path component");
   parts.push_back(part); begin=end;
  }
  if(parts.empty()) return false;
  std::uint32_t directory_sector=root_sector_,directory_size=root_size_;
  for(std::size_t i=0;i<parts.size();++i) {
   XdvdfsFileEntry entry{};
   if(!find_in_directory(directory_sector,directory_size,parts[i],entry)) return false;
   if(i+1U==parts.size()) { result=std::move(entry); return true; }
   if(!entry.is_directory) return fail("XDVDFS path component is not a directory");
   directory_sector=entry.first_sector; directory_size=entry.size;
  }
  return false;
 }
private:
 static std::uint16_t le16(const std::uint8_t*p){return static_cast<std::uint16_t>(p[0]|(static_cast<std::uint16_t>(p[1])<<8));}
 static std::uint32_t le32(const std::uint8_t*p){return static_cast<std::uint32_t>(p[0])|(static_cast<std::uint32_t>(p[1])<<8)|(static_cast<std::uint32_t>(p[2])<<16)|(static_cast<std::uint32_t>(p[3])<<24);}
 static bool equal_name(std::string_view a,std::string_view b){if(a.size()!=b.size())return false;for(std::size_t i=0;i<a.size();++i)if(std::tolower(static_cast<unsigned char>(a[i]))!=std::tolower(static_cast<unsigned char>(b[i])))return false;return true;}
 bool read_at(std::uint64_t offset,std::uint8_t* output,std::size_t count) {
  if(!file_.is_open()||(!output&&count)||offset>image_size_||count>image_size_-offset||
     offset>static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max())||
     count>static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) return false;
  file_.clear();
  file_.seekg(static_cast<std::streamoff>(offset),std::ios::beg);
  if(!file_) return false;
  if(count==0) return true;
  file_.read(reinterpret_cast<char*>(output),static_cast<std::streamsize>(count));
  return file_.gcount()==static_cast<std::streamsize>(count);
 }
 bool find_in_directory(std::uint32_t directory_sector,std::uint32_t directory_size,
                       std::string_view wanted,XdvdfsFileEntry& result) {
  if(wanted.empty()||directory_size==0||directory_size>64U*1024U*1024U||
     !range_valid(directory_sector,directory_size)) return fail("invalid XDVDFS directory extent");
  std::vector<std::uint8_t> dir(directory_size);
  const std::uint64_t base=static_cast<std::uint64_t>(directory_sector)*kSectorSize;
  if(!read_at(base,dir.data(),dir.size())) return fail("unable to read XDVDFS directory");
  std::vector<std::uint32_t> todo{0}; std::vector<bool> seen(dir.size(),false);
  while(!todo.empty()) {
   const auto pos=todo.back(); todo.pop_back();
   if(pos==0xFFFFU) continue;
   if(pos>=dir.size()||seen[pos]) return fail("invalid or cyclic XDVDFS directory index");
   seen[pos]=true;
   if(dir.size()-pos<14U) return fail("truncated XDVDFS directory entry");
   const auto* e=dir.data()+pos;
   const auto left=le16(e),right=le16(e+2);
   const auto sector=le32(e+4),size=le32(e+8);
   const auto attr=e[12],len=e[13];
   if(!len||len>dir.size()-pos-14U) return fail("invalid XDVDFS filename length");
   std::string name(reinterpret_cast<const char*>(e+14),len);
   if(equal_name(name,wanted)) {
    if(!range_valid(sector,size)) return fail("XDVDFS entry extent outside ISO");
    result={std::move(name),sector,size,(attr&kDirectoryAttribute)!=0};
    return true;
   }
   if(right!=0xFFFFU) todo.push_back(static_cast<std::uint32_t>(right)*4U);
   if(left!=0xFFFFU) todo.push_back(static_cast<std::uint32_t>(left)*4U);
  }
  return false;
 }
 bool range_valid(std::uint32_t s,std::uint32_t n)const{std::uint64_t o=static_cast<std::uint64_t>(s)*kSectorSize;return o<=image_size_&&n<=image_size_-o;}
 bool fail(const char*m){error_=m;if(file_.is_open())file_.close();return false;}
 std::ifstream file_; std::uint64_t image_size_{0}; std::uint32_t root_sector_{0},root_size_{0}; std::string error_;
};
}