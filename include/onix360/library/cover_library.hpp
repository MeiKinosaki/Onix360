#pragma once
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>
namespace onix360::covers {
struct CoverRecord { std::string game_id; std::string title; std::string image_url; };
class CoverLibrary {
public:
 using Download = bool(*)(std::string_view url,const std::filesystem::path& destination,void* context);
 explicit CoverLibrary(std::filesystem::path directory):directory_(std::move(directory)){}
 static bool valid_game_id(std::string_view id) noexcept {
  if(id.empty()||id.size()>64)return false;
  for(unsigned char c:id)if(!std::isalnum(c)&&c!='-'&&c!='_')return false;
  return true;
 }
 static bool valid_image_url(std::string_view url) noexcept {
  constexpr std::string_view scheme="https://";
  if(url.size()<=scheme.size()||url.substr(0,scheme.size())!=scheme)return false;
  const auto authority_end=url.find_first_of("/?#",scheme.size());
  const auto host=url.substr(scheme.size(),authority_end==std::string_view::npos?url.size()-scheme.size():authority_end-scheme.size());
  if(host.empty()||host.size()>253||host.front()=='.'||host.back()=='.')return false;
  for(unsigned char ch:url)if(ch<=0x20||ch==0x7f||ch=='\\')return false;
  std::size_t label_start=0;
  while(label_start<host.size()){
   const auto dot=host.find('.',label_start);
   const auto label=host.substr(label_start,dot==std::string_view::npos?host.size()-label_start:dot-label_start);
   if(label.empty()||label.size()>63||label.front()=='-'||label.back()=='-')return false;
   for(unsigned char ch:label)if(!std::isalnum(ch)&&ch!='-')return false;
   if(dot==std::string_view::npos)break;
   label_start=dot+1;
  }
  return true;
 }
 std::filesystem::path cover_path(std::string_view id)const {
  if(!valid_game_id(id))return {};
  return directory_/(std::string(id)+".jpg");
 }
 static bool valid_jpeg_file(const std::filesystem::path& path) {
  std::error_code ec;
  if(!std::filesystem::is_regular_file(path,ec)||ec)return false;
  const auto size=std::filesystem::file_size(path,ec);
  if(ec||size<4||size>8ULL*1024ULL*1024ULL)return false;
  std::ifstream image(path,std::ios::binary);
  unsigned char signature[2]{},tail[2]{};
  image.read(reinterpret_cast<char*>(signature),2);
  image.seekg(-2,std::ios::end);image.read(reinterpret_cast<char*>(tail),2);
  return image&&signature[0]==0xFF&&signature[1]==0xD8&&tail[0]==0xFF&&tail[1]==0xD9;
 }
 bool has_cover(std::string_view id)const {
  const auto path=cover_path(id);
  return !path.empty()&&valid_jpeg_file(path);
 }
 // Imports a user-selected JPEG into the per-game cover cache without replacing an existing cover.
 bool import_cover(std::string_view game_id,const std::filesystem::path& source)const {
  if(!valid_game_id(game_id)||source.empty())return false;
  if(!valid_jpeg_file(source))return false;
  std::error_code ec;
  if(has_cover(game_id))return false;
  std::filesystem::create_directories(directory_,ec);if(ec)return false;
  const auto target=cover_path(game_id);auto temporary=target;temporary += ".import";
  std::filesystem::remove(temporary,ec);ec.clear();
  if(!std::filesystem::copy_file(source,temporary,std::filesystem::copy_options::none,ec)||ec){
   std::filesystem::remove(temporary,ec);return false;
  }
  if(std::filesystem::exists(target,ec)||ec){std::filesystem::remove(temporary,ec);return false;}
  std::filesystem::rename(temporary,target,ec);
  if(ec){std::filesystem::remove(temporary,ec);return false;}
  return true;
 }
 // Returns a cached image first; otherwise downloads once through the configured transport.
 bool ensure_cover(const CoverRecord& game,Download download,void* context=nullptr)const {
  if(!valid_game_id(game.game_id)||!valid_image_url(game.image_url)||!download)return false;
  if(has_cover(game.game_id))return true;
  std::error_code ec;std::filesystem::create_directories(directory_,ec);if(ec)return false;
  auto target=cover_path(game.game_id),temporary=target;temporary += ".part";
  std::filesystem::remove(temporary,ec);ec.clear();
  if(!download(game.image_url,temporary,context)){std::filesystem::remove(temporary,ec);return false;}
  if(!valid_jpeg_file(temporary)){std::filesystem::remove(temporary,ec);return false;}
  // A corrupt stale cache entry is not usable; remove it only after the replacement is verified.
  if(std::filesystem::exists(target,ec)){
   if(ec||!std::filesystem::remove(target,ec)||ec){std::filesystem::remove(temporary,ec);return false;}
  } else if(ec){std::filesystem::remove(temporary,ec);return false;}
  std::filesystem::rename(temporary,target,ec);
  if(ec){std::filesystem::remove(temporary,ec);return false;}
  return true;
 }
 std::vector<std::filesystem::path> cached_covers()const {
  std::vector<std::filesystem::path> result;std::error_code ec;
  if(!std::filesystem::is_directory(directory_,ec)||ec)return result;
  for(std::filesystem::directory_iterator it(directory_,ec),end;!ec&&it!=end;it.increment(ec)){
   if(it->is_regular_file(ec)&&!ec&&it->path().extension()==".jpg")result.push_back(it->path());
  }
  return result;
 }
private:
 std::filesystem::path directory_;
};
}