// SPDX-License-Identifier: GPL-3.0-or-later
#include "discovery.h"
#include "../core/utf8.h"
#include <algorithm>
#include <cctype>
#include <unordered_set>
namespace discovery {
std::string displayTitle(const std::string&raw,const std::string&fallback){
 std::string s;bool space=true;for(char32_t c:utf8::decode(raw)){
  if(c<32 || c==127 || c==' ' || c=='\t' || c=='\n'){if(!space){s+=' ';space=true;}continue;}
  s+=utf8::encode(c);space=false;
 }if(!s.empty() && s.back()==' ')s.pop_back();return s.empty()?fallback:s;
}
std::string categoryTitle(const std::string&raw){
 // Decorative separators become spaces, never a guessed content classification.
 std::string clean;bool space=true;
 for(char32_t c:utf8::decode(raw)){
  if(c=='|' || c=='_' || c=='*' || c=='[' || c==']' || c==0x2502 || c==0x2501 || c==0x2022 || c<33){if(!space){clean+=' ';space=true;}continue;}
  clean+=utf8::encode(c);space=false;
 }
 while(!clean.empty() && (clean.back()==' ' || clean.back()=='-'))clean.pop_back();
 while(!clean.empty() && (clean.front()==' ' || clean.front()=='-'))clean.erase(clean.begin());
 // Title-case ALL-CAPS ASCII words longer than3; keep short source/language/
 // quality identifiers (TR,US,HD,4K) and existing mixed-case titles unchanged.
 size_t start=0;
 while(start<clean.size()){
  size_t end=clean.find(' ',start);if(end==std::string::npos)end=clean.size();bool caps=end-start>3;
  for(size_t i=start;i<end;i++)if((unsigned char)clean[i]>=128 || (clean[i]>='a' && clean[i]<='z'))caps=false;
  if(caps) { for(size_t i=start+1;i<end;i++)clean[i]=(char)std::tolower((unsigned char)clean[i]); }
  start=end+1;
 }
 return clean;
}
namespace {
template<class C> std::vector<Row> section(const C&catalog,bool series,const std::set<std::string>&favorites,bool addon){
 std::vector<Row> rows;const auto&items=catalog.items();const std::string prefix=series?"series:":"movies:";
 auto bounded=[&](const std::vector<int>&indexes,bool dated){
  std::vector<int>out;std::unordered_set<std::string>seen;
  for(int i:indexes){if(i<0 || (size_t)i>=items.size())continue;const auto&item=items[(size_t)i];auto id=iptv::itemId(item);
   if(id.empty() || (dated && iptv::addedOf(item)<=0) || !seen.insert(id).second)continue;
   out.push_back(i);if(out.size()==MAX_ITEMS)break;
  }return out;
 };
 auto add=[&](Kind kind,const std::string&key,const std::string&title,const std::vector<int>&indexes){
  auto unique=bounded(indexes,kind==Kind::Recent);if(unique.empty())return;
  // Do not show several collection headings with exactly the same shelf.
  auto set=unique;std::sort(set.begin(),set.end());for(const auto&r:rows){auto previous=r.items;std::sort(previous.begin(),previous.end());if(set==previous)return;}
  rows.push_back({prefix+key,title,kind,series,std::move(unique)});
 };
 auto saved=catalog.favorites(favorites);add(Kind::Favorites,"favorites","",saved);
 if(!addon){auto recent=catalog.all();auto limit=std::min(MAX_ITEMS,recent.size());
  std::partial_sort(recent.begin(),recent.begin()+limit,recent.end(),[&](int a,int b){auto x=iptv::addedOf(items[(size_t)a]),y=iptv::addedOf(items[(size_t)b]);return x!=y?x>y:a<b;});
  recent.resize(limit);add(Kind::Recent,"recent","",recent);
 }
 // Breadth before long provider category lists: interleave their first titles.
 std::vector<int>explore;std::unordered_set<std::string>seen;
 for(size_t depth=0;depth<MAX_ITEMS && explore.size()<MAX_ITEMS;depth++){
  for(const auto&c:catalog.categories()){
   const auto&ids=catalog.inCategory(c.id);if(depth>=ids.size())continue;int i=ids[depth];
   if(seen.insert(iptv::itemId(items[(size_t)i])).second)explore.push_back(i);
   if(explore.size()==MAX_ITEMS)break;
  }
 }
 if(explore.empty())explore=catalog.all();
 if(!addon)add(Kind::Explore,"explore","",explore);
 size_t added=0;
 for(const auto&c:catalog.categories()){
  auto title=categoryTitle(c.name);if(title.empty())continue;
  add(Kind::Category,"category:"+c.id,title,catalog.inCategory(c.id));if(++added>=10)break;
 }
 return rows;
}
}
std::vector<Row>build(const iptv::MovieCatalog&m,const iptv::SeriesCatalog&s,const std::set<std::string>&mf,const std::set<std::string>&sf,bool addon){
 auto movies=section(m,false,mf,addon),series=section(s,true,sf,addon);std::vector<Row>out;
 for(size_t i=0;out.size()<MAX_ROWS && (i<movies.size() || i<series.size());i++){
  if(i<movies.size())out.push_back(std::move(movies[i]));
  if(i<series.size() && out.size()<MAX_ROWS)out.push_back(std::move(series[i]));
 }return out;
}
}
