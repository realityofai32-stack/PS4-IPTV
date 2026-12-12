// SPDX-License-Identifier: GPL-3.0-or-later
#include "../../src/media/local_media.h"
#include <cassert>
#include <cerrno>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <fstream>
#include <set>
#include <iostream>
static unsigned attemptedLstat;
extern "C" int __wrap_lstat(const char*,struct stat*){attemptedLstat++;errno=ENOSYS;return -1;}
int main(int argc,char**argv){assert(argc==3);auto formats=localmedia::ffmpegFormats();assert(formats.supported("mp4") && formats.supported("ts") && !formats.supported("mkv"));
 for(int n=1;n<3;n++){
  localmedia::Root root{std::string(argv[n])+"/",false,0,false};auto listing=localmedia::list(root,root.path,formats);assert(listing.ok);
  std::set<std::string>names;for(const auto&e:listing.entries)if(!e.directory){assert(e.size>0);names.insert(e.name);}
  for(const char*file:{"01 Movie 1080p24 AAC.mp4","02 High bitrate 1080p30 AAC.mp4","03 Sports stress 1080p50 AAC.mp4","04 Sports stress 1080p60 AAC.mp4","05 Software fallback refs8.mp4"})assert(names.count(file));
 }
 char pattern[]="/tmp/v7-hw2-files-XXXXXX";char*base=mkdtemp(pattern);assert(base);std::string p=base;mkdir((p+"/real").c_str(),0700);std::ofstream(p+"/real/Film.MP4")<<"test";std::ofstream(p+"/other.txt")<<"test";
 assert(!symlink((p+"/real").c_str(),(p+"/link").c_str()));assert(!symlink((p+"/real/Film.MP4").c_str(),(p+"/Linked.mp4").c_str()));mkfifo((p+"/pipe.mp4").c_str(),0600);
 localmedia::Root root{p+"/",false,0,false};auto listing=localmedia::list(root,p,formats);assert(listing.ok && listing.entries.size()==1 && listing.entries[0].directory);assert(!localmedia::list(root,p+"/link",formats).ok);assert(!localmedia::list(root,p+"/real/../..",formats).ok);
 auto child=localmedia::list(root,p+"/real",formats);assert(child.ok && child.entries.size()==1 && child.entries[0].name=="Film.MP4");
 assert(attemptedLstat==0);std::cout<<"PASS actual minimal FFmpeg5 MP4/TS registration (Matroska disabled in host oracle), all5 packaged and USB clips, native-compatible no-follow listing/nested directories, symlink/FIFO/traversal refusal; lstat deliberately ENOSYS and never called\n";
}
