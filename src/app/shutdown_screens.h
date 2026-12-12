// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <vector>
#include <utility>
#include <set>
namespace appshutdown {
// Screens reference App members from their destructors. Detach/delete them in
// App's destructor BODY, before Playback, stores and services lose their lifetime.
// Pending navigation owns not-yet-attached screens; graveyard owns detached ones.
template<class T>std::vector<T*> takeScreens(std::vector<T*>&stack,std::vector<T*>&graveyard,std::vector<std::pair<int,T*>>&pending){
 std::vector<T*>out;std::set<T*>seen;
 auto add=[&](T*p){if(p && seen.insert(p).second)out.push_back(p);};
 for(auto i=stack.rbegin();i!=stack.rend();++i)add(*i);
 for(T*p:graveyard)add(p);
 for(auto&p:pending)add(p.second);
 stack.clear();graveyard.clear();pending.clear();return out;
}
}
