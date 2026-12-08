#pragma once
#include "onix360/disc/iso_image.hpp"
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
namespace onix360::xbox {
enum class Platform { Unknown, OriginalXbox, Xbox360 };
enum class MediaKind { Unknown, XbeExecutable, XexExecutable, IsoImage };
struct MediaInfo {
 Platform platform{Platform::Unknown};
 MediaKind kind{MediaKind::Unknown};
 std::filesystem::path path;
 std::string detail;
};
class OriginalXboxMedia {
public:
 static constexpr std::uint32_t kMinimumXbeHeaderSize=0x178U;
 static bool inspect_xbe(const std::filesystem::path& path, MediaInfo& out) {
  out={}; std::ifstream in(path,std::ios::binary); if(!in) return false;
  std::array<std::uint8_t,0x178> h{};
  in.read(reinterpret_cast<char*>(h.data()),static_cast<std::streamsize>(h.size()));
  if(in.gcount()!=static_cast<std::streamsize>(h.size())||h[0]!='X'||h[1]!='B'||h[2]!='E'||h[3]!='H') return false;
  const auto header_size=be32(h.data()+0x108);
  const auto image_size=be32(h.data()+0x10C);
  const auto base=be32(h.data()+0x104);
  if(header_size<kMinimumXbeHeaderSize||header_size>image_size||image_size==0||base==0) return false;
  out={Platform::OriginalXbox,MediaKind::XbeExecutable,path,"XBEH header recognized; executable not loaded"};
  return true;
 }
 static MediaInfo detect(const std::filesystem::path& path) {
  MediaInfo out{}; out.path=path;
  auto ext=path.extension().string();
  for(char& c:ext) c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if(ext==".xbe") { if(!inspect_xbe(path,out)) out={Platform::Unknown,MediaKind::Unknown,path,"invalid or unreadable XBE"}; return out; }
  if(ext==".xex") { out.platform=Platform::Xbox360; out.kind=MediaKind::XexExecutable; out.detail="XEX candidate; full validation remains with XEX loader"; return out; }
  if(ext!=".iso") return out;
  disc::IsoImage iso;
  if(!iso.open(path.string())) { out.detail="ISO is not recognized as XDVDFS"; return out; }
  disc::XdvdfsFileEntry entry{};
  if(iso.find_file("default.xbe",entry)&&!entry.is_directory) {
   out.platform=Platform::OriginalXbox; out.kind=MediaKind::IsoImage; out.detail="XDVDFS image contains default.xbe";
  } else if(iso.find_file("default.xex",entry)&&!entry.is_directory) {
   out.platform=Platform::Xbox360; out.kind=MediaKind::IsoImage; out.detail="XDVDFS image contains default.xex";
  } else out.detail="XDVDFS recognized, but no root default.xbe/default.xex was found";
  return out;
 }
private:
 static std::uint32_t be32(const std::uint8_t* p) {
  return (static_cast<std::uint32_t>(p[0])<<24)|(static_cast<std::uint32_t>(p[1])<<16)|(static_cast<std::uint32_t>(p[2])<<8)|p[3];
 }
};
} // namespace onix360::xbox
