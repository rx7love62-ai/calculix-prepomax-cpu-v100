#pragma once
#include "grid_contract.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ccx_cert::detail {
inline void require(bool ok, const char* reason) {
    if (!ok) throw std::runtime_error(reason);
}
using P3 = std::array<double,3>;
using Indices = std::array<int,10>;
using Sets = std::map<std::string,std::vector<int>>;
struct Node { int id; P3 p; };
struct Element { int id; Indices v{}; };
struct Bc { std::string target; int mask; };
struct Deck {
    std::vector<Node> nodes;
    std::vector<Element> elements;
    std::unordered_map<int,int> node_index;
    Sets nsets, esets;
    std::map<std::string,P3> materials; // E, nu, defined
    std::map<std::string,double> densities;
    std::vector<std::pair<std::string,std::string>> sections;
    int kind=0, steps=0;
    bool uniform_material=true;
    P3 elastic{};
};
inline std::string_view trim(std::string_view s) {
    auto b=s.find_first_not_of(" \t\r");
    return b==s.npos ? std::string_view{} : s.substr(b,s.find_last_not_of(" \t\r")-b+1);
}
inline std::string upper(std::string_view s) {
    std::string t;
    t.reserve(s.size());
    for (char c:s) if(c!=' '&&c!='\t') t+=c>='a'&&c<='z'?char(c-'a'+'A'):c;
    return t;
}
struct Fields {
    std::array<std::string_view,16> f{};
    int n=0;
    explicit Fields(std::string_view s) {
        for(;;) {
            auto k=s.find(',');
            require(n < 16,"too_many_fields");
            f[n++]=trim(s.substr(0,k));
            if(k==s.npos)break;
            s.remove_prefix(k+1);
            if(trim(s).empty())break; // harmless optional final comma
        }
    }
    std::string_view operator[](int i) const { return f[i]; }
};
inline int integer(std::string_view s) {
    require(!s.empty()&&s.size()<=10,"invalid_integer_width");
    if(!s.empty()&&s.front()=='+')s.remove_prefix(1);
    int v=0;
    require(!s.empty() && s.size()<=10,"invalid_integer");
    auto end=s.data()+s.size();
    const auto parsed=std::from_chars(s.data(),end,v);
    require(parsed.ptr==end&&parsed.ec==std::errc{}&&v>0,"invalid_positive_id");
    return v;
}
inline double real(std::string_view s) {
    char local[24]{};
    require(!s.empty() && s.size()<=20,"invalid_real_width");
    if(s.front()=='+')s.remove_prefix(1);
    std::copy(s.begin(),s.end(),local);
    for(auto& c:local) if(c=='d'||c=='D') c='E';
    double v=0;
    auto end=local+s.size();
    const auto parse=std::from_chars(local,end,v,std::chars_format::general);
    require(parse.ptr==end&&parse.ec==std::errc{}&&std::isfinite(v),"invalid_real");
    return v;
}
inline std::string name(std::string_view v) {
    std::string n=upper(v);
    require(!n.empty()&&n.size()<=70&&((n[0]>='A'&&n[0]<='Z')||n[0]=='_'),"invalid_set_or_material_name");
    for(char c:n)require((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||c=='.',"invalid_name_character");
    return n;
}
struct Options {
    std::map<std::string,std::string> m;
    explicit Options(const Fields& f) {
        for(int i=1;i<f.n;++i) {
            auto x=upper(f[i]);
            auto k=x.find('=');
            auto val=k==x.npos?std::string{}:x.substr(k+1);
            require(k==x.npos||!val.empty(),"empty_option");
            require(m.emplace(x.substr(0,k),val).second,"duplicate_option");
        }
    }
    void allow(std::initializer_list<std::string_view> names) const {
        for(const auto& kv:m)
            require(std::find(names.begin(),names.end(),kv.first)!=names.end(),"unsupported_card_option");
    }
    std::string get(const char* k) const { auto it=m.find(k);return it==m.end()?std::string{}:it->second; }
    bool has(const char* k) const { return m.find(k)!=m.end(); }
};
inline void add_set(Deck& deck,Sets& sets,const std::string& set_name,const Fields& f,bool generate,bool nodes) {
    auto& dest=sets[set_name];
    size_t max_elements=nodes?deck.nodes.size():deck.elements.size();
    if(generate) {
        require(f.n==2||f.n==3,"invalid_generate");
        int first=integer(f[0]),last=integer(f[1]),step=f.n==3?integer(f[2]):1;
        require(last>=first&&(last-first)%step==0&&size_t((last-first)/step)+1<=max_elements,"invalid_generate_range");
        for(int64_t id=first;id<=last;id+=step) dest.push_back(int(id));
    } else {
        for(int i=0;i<f.n;++i) {
            auto atom=f[i];
            if(!atom.empty()&&((atom.front()>='0'&&atom.front()<='9')||atom.front()=='+'))
                dest.push_back(integer(atom));
            else {
                auto key=name(atom);
                auto it=sets.find(key);
                require(it!=sets.end()&&key!=set_name&&it->second.size()<=max_elements,"undefined_or_self_referencing_set");
                dest.insert(dest.end(),it->second.begin(),it->second.end());
            }
        }
    }
    // Union semantics permit a repeated small set, but never expand nested references without bound.
    if(dest.size()>2*std::max(max_elements,size_t(1024))) {
        std::sort(dest.begin(),dest.end());dest.erase(std::unique(dest.begin(),dest.end()),dest.end());
        require(dest.size()<=max_elements,"set_size");
    }
}
template<class F> inline void each_id(const std::string& target,const Sets& sets,F fun) {
    if(!target.empty()&&((target.front()>='0'&&target.front()<='9')||target.front()=='+')) {
        fun(integer(target));return;
    }
    auto found=sets.find(name(target));
    require(found!=sets.end()&&!found->second.empty(),"undefined_or_empty_set");
    for(int id:found->second)fun(id);
}
enum class Card { none, heading, node, element, nset, elset, elastic, density, bc, cload, dload, time, output };
struct Grid {
    GridHeader header{};
    std::vector<int> map;
};
}
