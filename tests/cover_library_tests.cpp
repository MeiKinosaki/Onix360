#include "onix360/library/cover_library.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
namespace {
int failures=0;
void check(bool ok,const char* message){if(!ok){std::cerr<<"FAIL: "<<message<<'\n';++failures;}}
bool fake_download(std::string_view url,const std::filesystem::path& path,void* context){
 auto* calls=static_cast<unsigned*>(context);++*calls;
 if(url!="https://covers.example/game.jpg")return false;
 std::ofstream out(path,std::ios::binary);const unsigned char jpeg[]={0xFF,0xD8,0xFF,0xD9};out.write(reinterpret_cast<const char*>(jpeg),sizeof(jpeg));out.close();return !out.fail();
}
bool failed_download(std::string_view,const std::filesystem::path&,void*){return false;}
bool write_jpeg(const std::filesystem::path& path){
 std::ofstream out(path,std::ios::binary);const unsigned char jpeg[]={0xFF,0xD8,0xFF,0xD9};
 out.write(reinterpret_cast<const char*>(jpeg),sizeof(jpeg));out.close();return !out.fail();
}
bool html_download(std::string_view,const std::filesystem::path& path,void*){std::ofstream out(path,std::ios::binary);out<<"<html>not an image</html>";out.close();return !out.fail();}
}
int main(){
 using namespace onix360::covers;
 const std::filesystem::path dir="onix360_cover_test";std::error_code ec;std::filesystem::remove_all(dir,ec);
 CoverLibrary library(dir);CoverRecord game{"GAME-123","Example Game","https://covers.example/game.jpg"};
 unsigned calls=0;
 check(!library.has_cover(game.game_id),"cover cache starts empty");
 check(CoverLibrary::valid_image_url("https://covers.example/game.jpg"),"accepts HTTPS image URL");
 check(!CoverLibrary::valid_image_url("http://covers.example/game.jpg"),"rejects plaintext HTTP image URL");
 check(!CoverLibrary::valid_image_url("file:///tmp/game.jpg"),"rejects local file URL");
 check(!CoverLibrary::valid_image_url("https://"),"rejects HTTPS URL without host");
 check(!CoverLibrary::valid_image_url("https://user@covers.example/game.jpg"),"rejects URL credentials");
 check(!CoverLibrary::valid_image_url("https://covers.example/game image.jpg"),"rejects whitespace in URL");
 check(!CoverLibrary::valid_image_url("https://-bad.example/game.jpg"),"rejects host labels beginning with hyphen");
 check(!CoverLibrary::valid_image_url("https://bad..example/game.jpg"),"rejects empty host labels");
 check(!CoverLibrary::valid_image_url("https://bad_host.example/game.jpg"),"rejects invalid host characters");
 check(!CoverLibrary::valid_image_url("https://bad-.example/game.jpg"),"rejects host labels ending with hyphen");
 CoverRecord insecure{"GAME-HTTP","Insecure","http://covers.example/game.jpg"};
 check(!library.ensure_cover(insecure,fake_download,&calls),"does not call downloader for insecure URL");
 check(calls==0,"insecure URL is rejected before transport");
 check(library.ensure_cover(game,fake_download,&calls),"downloads missing cover");
 check(library.has_cover(game.game_id),"stores downloaded cover in cache");
 check(calls==1,"downloads only once");
 check(library.ensure_cover(game,fake_download,&calls)&&calls==1,"reuses cached cover");
 check(library.cached_covers().size()==1,"enumerates cached covers");
 const auto corrupt_path=library.cover_path("GAME-CORRUPT");
 {std::ofstream out(corrupt_path,std::ios::binary);out<<"broken-cache";}
 CoverRecord corrupt{"GAME-CORRUPT","Corrupt cache","https://covers.example/game.jpg"};
 check(!library.has_cover(corrupt.game_id),"rejects corrupt cached JPEG");
 check(library.ensure_cover(corrupt,fake_download,&calls),"replaces corrupt cached cover with verified JPEG");
 check(library.has_cover(corrupt.game_id),"verified replacement is available in cache");
 CoverRecord invalid{"../escape","Invalid","https://covers.example/game.jpg"};
 check(!library.ensure_cover(invalid,fake_download,&calls),"rejects unsafe game identifier");
 CoverRecord broken{"GAME-FAIL","Broken","https://covers.example/fail.jpg"};
 check(!library.ensure_cover(broken,failed_download,nullptr),"does not publish failed download");
 check(!library.has_cover(broken.game_id),"failed download leaves no cached cover");
 CoverRecord html{"GAME-HTML","HTML response","https://covers.example/html.jpg"};
 check(!library.ensure_cover(html,html_download,nullptr),"rejects non-JPEG response");
 check(!library.has_cover(html.game_id),"invalid image is not cached");
 const auto imported_source=dir/"manual.jpg";
 check(write_jpeg(imported_source),"creates local JPEG fixture");
 check(library.import_cover("GAME-MANUAL",imported_source),"imports local JPEG cover");
 check(library.has_cover("GAME-MANUAL"),"imported cover is visible in cache");
 check(!library.import_cover("GAME-MANUAL",imported_source),"does not overwrite existing cover");
 check(!library.import_cover("../unsafe",imported_source),"rejects unsafe import identifier");
 const auto invalid_source=dir/"not-image.jpg";
 {std::ofstream out(invalid_source);out<<"not jpeg";}
 check(!library.import_cover("GAME-BAD",invalid_source),"rejects non-JPEG local file");
 check(!library.has_cover("GAME-BAD"),"invalid local file is not cached");
 std::filesystem::remove_all(dir,ec);return failures?EXIT_FAILURE:EXIT_SUCCESS;
}