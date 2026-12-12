// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../iptv/catalog.h"
#include <set>
namespace discovery {
constexpr size_t MAX_ROWS=14,MAX_ITEMS=24;
enum class Kind { Favorites, Recent, Explore, Category };
struct Row {std::string key,title;Kind kind=Kind::Category;bool series=false;std::vector<int>items;int focus=0,first=0;std::string focusedId;};
// Provider data/local favorites only. No inferred popularity, genre or ratings.
std::vector<Row> build(const iptv::MovieCatalog&,const iptv::SeriesCatalog&,
 const std::set<std::string>&movieFavorites,const std::set<std::string>&seriesFavorites,bool addon);
std::string categoryTitle(const std::string&);
std::string displayTitle(const std::string&,const std::string&fallback);
}
