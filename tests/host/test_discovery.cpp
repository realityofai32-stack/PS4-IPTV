// SPDX-License-Identifier: GPL-3.0-or-later
#include "check.h"
#include "../../src/app/discovery.h"
#include "../../src/ui/layout.h"
#include <set>
TEST(discovery_curates_only_provider_data_and_favorites){
 iptv::MovieCatalog m;iptv::SeriesCatalog s;std::vector<iptv::Movie>movies;
 for(int i=0;i<70;i++){iptv::Movie v;v.streamId=std::to_string(i);v.title=i%3?"A distinct title":"";v.year=2000+i%20;v.categoryId=i%2?"a":"b";v.added=i%4?i:0;movies.push_back(v);}
 // A repeated identity is one card. Distinct provider ids with identical names
 // remain alternatives; do not merge dubs or infer metadata from title similarity.
 movies.push_back(movies[20]);m.assign({{"a","TR | ACTION",""},{"b","*** COMEDY ***",""}},movies);
 iptv::Series series;series.seriesId="s1";series.title="Series";series.categoryId="s";s.assign({{"s","Series",""}},{series});
 auto rows=discovery::build(m,s,{"2","20","missing"},{"s1"},false);CHECK(rows.size()<=discovery::MAX_ROWS);
 bool recent=false,favorite=false,explore=false;
 for(const auto&r:rows){CHECK(!r.items.empty() && r.items.size()<=discovery::MAX_ITEMS);std::set<std::string>seen;
  for(int i:r.items){auto id=r.series?iptv::itemId(s.items()[(size_t)i]):iptv::itemId(m.items()[(size_t)i]);CHECK(seen.insert(id).second);}
  if(r.kind==discovery::Kind::Recent){recent=true;for(int i:r.items)CHECK(m.items()[(size_t)i].added>0);}
  if(r.kind==discovery::Kind::Favorites && !r.series){favorite=true;CHECK(r.items.size()==2);}
  if(r.kind==discovery::Kind::Explore)explore=true;
 }
 CHECK(recent && favorite && explore);
}
TEST(discovery_unknown_metadata_is_not_invented){
 CHECK_EQ(discovery::categoryTitle(" *** TR | ACTION_MOVIES *** "),std::string("TR Action Movies"));
 CHECK_EQ(discovery::categoryTitle("Netflix Originals"),std::string("Netflix Originals"));
 CHECK_EQ(discovery::categoryTitle("||||***"),std::string());
 CHECK_EQ(discovery::displayTitle("  A\n  title\t ","Unknown"),std::string("A title"));
 CHECK_EQ(discovery::displayTitle(" \t\n","Unknown"),std::string("Unknown"));
 iptv::MovieCatalog m;iptv::SeriesCatalog s;iptv::Movie v;v.streamId="only";m.assign({}, {v});auto rows=discovery::build(m,s,{}, {},false);
 CHECK(rows.size()==1 && rows[0].kind==discovery::Kind::Explore);CHECK(rows[0].items[0]==0);CHECK(m.items()[0].year==0 && m.items()[0].rating==0);
 auto addons=discovery::build(m,s,{}, {},true);for(const auto&r:addons)CHECK(r.kind!=discovery::Kind::Recent);
}
TEST(discovery_geometry_shelves_fit_the_screen){
 namespace D=layout::discover;
 const float step=D::POSTER_W+D::GAP;
 CHECK(D::META_Y>=D::TITLE_Y+80 && D::PANEL_Y>=D::META_Y+50);
 CHECK(D::COLUMNS*step-D::GAP<=layout::CONTENT_W);                                       // six whole posters in the safe area
 CHECK(layout::SAFE_X+D::COLUMNS*step+40<=layout::SCREEN_W);                             // the 7th shows at the edge
 CHECK(layout::SAFE_X+(D::SLOTS-1)*step>=layout::SCREEN_W);                              // the slots cover a moving shelf
 CHECK(D::PANEL_Y+D::POSTER_TOP+D::POSTER_H*1.02f+10<=D::PANEL_Y+D::SHELF_PITCH);        // the enlarged focus is clear of the next heading
 const float nextPosters=D::PANEL_Y+D::SHELF_PITCH+D::POSTER_TOP;
 CHECK(D::PANEL_BOTTOM-nextPosters>=100 && D::PANEL_BOTTOM<=layout::HINTS_Y);            // the next shelf's top shows above the hints
 CHECK(D::PANEL_Y+(D::SHELVES-1)*D::SHELF_PITCH>=D::PANEL_BOTTOM);                       // the shelves cover a vertical glide
 CHECK(D::SHELVES*D::SLOTS<=24);
}
