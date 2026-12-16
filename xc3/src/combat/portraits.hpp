// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string_view>
#include <vector>
#include <zstd.h>

namespace combat::xc3 {
// The host owns this texture. Only a member and a destination rectangle
// need to cross the plug-in boundary. Never persist the source or pixels.
struct Portraits {
    struct Rect { float u0,v0,u1,v1; };
    static constexpr unsigned width=960,height=1440,cell=160;
    static constexpr unsigned cell_count=(width/cell)*(height/cell);
    static_assert(cell_count<=64);
    std::vector<std::uint8_t> bc7;
    std::array<std::optional<Rect>,44> members{};
    std::array<std::uint64_t,44> allowed{};
    std::array<Rect,cell_count> rectangles{};
    std::optional<Rect> uv(std::uint32_t member) const noexcept {
        if(!member || member>members.size()) return {};
        return members[member-1];
    }
    std::optional<Rect> uv(std::uint32_t member,std::uint32_t index) const noexcept {
        if(!member || member>allowed.size() || index>=cell_count ||
           !(allowed[member-1] & (std::uint64_t{1}<<index))) return {};
        return rectangles[index];
    }
    // Blocking. Invoke once on a background worker, never from an event
    // hook or HUD callback. romfs is the configured upgrade content root.
    static std::optional<Portraits> load(const std::filesystem::path& romfs) noexcept;
};

namespace portrait_detail {
using Bytes=std::span<const std::uint8_t>;
using Buffer=std::vector<std::uint8_t>;
using U32=std::uint32_t;
struct Invalid {};
inline void require(bool test){ if(!test) throw Invalid{}; }
inline Bytes slice(Bytes b,std::size_t offset,std::size_t length){
    require(offset<=b.size() && length<=b.size()-offset);
    return b.subspan(offset,length);
}
template<class T=U32> T get(Bytes b,std::size_t offset){
    static_assert(std::endian::native==std::endian::little);
    T value;
    std::memcpy(&value,slice(b,offset,sizeof value).data(),sizeof value);
    return value;
}
inline bool matches(Bytes b,std::size_t at,std::string_view text){
    return !std::memcmp(slice(b,at,text.size()).data(),text.data(),text.size());
}
inline Buffer read(std::ifstream& file,std::uint64_t at,std::size_t size){
    require(at<=std::uint64_t(INT64_MAX)-size);
    Buffer data(size);
    file.seekg(std::streamoff(at));
    require(bool(file.read(reinterpret_cast<char*>(data.data()),std::streamsize(size))));
    return data;
}

// Read only the requested trie path. An invalid edge or suffix is a
// lookup failure. Even a cyclic index cannot extend the search.
inline Bytes record(Bytes index,std::string_view path){
    require(matches(index,0,"arh1"));
    const auto strings=slice(index,get(index,12),get(index,16));
    const auto nodes=slice(index,get(index,20),get(index,24));
    const auto files=slice(index,get(index,28),std::size_t(get(index,32))*24);
    require(nodes.size()%8==0 && strings.size()%4==0);
    const U32 key=get(index,36)^0xf3f35353u;
    U32 node=0;
    for(std::size_t pos=0;pos<=path.size();++pos){
        const U32 next=get(nodes,std::size_t(node)*8)^key;
        if(next&0x80000000u){
            const std::size_t at=0u-next;
            auto suffix=path.substr(pos);
            const auto tail=slice(strings,at,suffix.size()+5);
            auto byte=[&](std::size_t i){return std::uint8_t(tail[i]^(key>>(8*((at+i)%4))));};
            for(std::size_t i=0;i<suffix.size();++i)
                require(byte(i)==std::uint8_t(suffix[i]));
            require(!byte(suffix.size()));
            U32 id=0;
            for(unsigned i=0;i<4;++i) id|=U32(byte(suffix.size()+1+i))<<(8*i);
            return slice(files,std::size_t(id)*24,24);
        }
        require(pos<path.size());
        const U32 child=next^std::uint8_t(path[pos]);
        require(child && (get(nodes,std::size_t(child)*8+4)^key)==node);
        node=child;
    }
    throw Invalid{};
}
inline Buffer unpack(Bytes header,Bytes compressed,std::string_view name,std::size_t size){
    require(size && size<=4u*1024*1024 && compressed.size()<=4u*1024*1024);
    require(header.size()==48 && matches(header,0,"xbc1") && get(header,4)==3 &&
            get(header,8)==size && get(header,12)==compressed.size() &&
            name.size()<28 && matches(header,20,name) && !header[20+name.size()]);
    require(ZSTD_getFrameContentSize(compressed.data(),compressed.size())==size &&
            ZSTD_findFrameCompressedSize(compressed.data(),compressed.size())==compressed.size());
    Buffer result(size);
    require(ZSTD_decompress(result.data(),size,compressed.data(),compressed.size())==size);
    return result;
}
struct Archive {
    Buffer index;
    std::ifstream data;
    explicit Archive(std::filesystem::path stem){
        std::ifstream header(stem.replace_extension(".arh"),std::ios::binary|std::ios::ate);
        const std::streamoff size=header.tellg();
        require(size>=40 && size<=8*1024*1024);
        index=read(header,0,std::size_t(size));
        data.open(stem.replace_extension(".ard"),std::ios::binary);
        require(bool(data));
    }
    Buffer extract(std::string_view path){
        auto entry=record(index,path);
        auto at=get<std::uint64_t>(entry,0);
        auto stored=get(entry,8),size=get(entry,12);
        require(get(entry,16)==2 && stored && stored<=4u*1024*1024);
        auto bytes=read(data,at,48+stored);
        return unpack(Bytes(bytes).first(48),Bytes(bytes).subspan(48),
                      path.substr(path.rfind('/')+1),size);
    }
};

// MurmurHash3 x86_32, seed zero, used by the hashed BDAT schema.
constexpr U32 hash(std::string_view text){
    U32 h=0;
    for(std::size_t pos=0;pos<text.size();pos+=4){
        U32 word=0;
        for(unsigned i=0;i<4 && pos+i<text.size();++i)
            word|=U32(std::uint8_t(text[pos+i]))<<(8*i);
        h^=std::rotl(word*0xcc9e2d51u,15)*0x1b873593u;
        if(pos+4<=text.size()) h=std::rotl(h,13)*5+0xe6546b64u;
    }
    h^=U32(text.size());
    h=(h^(h>>16))*0x85ebca6bu;
    h=(h^(h>>13))*0xc2b2ae35u;
    return h^(h>>16);
}
inline Bytes rows(Bytes file,std::string_view name,U32 columns,U32 count,U32 stride,
                  U32 field,U32 offset,std::string_view field_name){
    require(matches(file,0,"BDAT") && get(file,12)==file.size());
    const U32 n=get(file,8);
    require(n && n<=512);
    Bytes result;
    for(unsigned i=0;i<n;++i){
        const auto at=get(file,16+4*i);
        const auto end=i+1<n?get(file,16+4*(i+1)):file.size();
        require(at>=16+4*n && at<end);
        auto t=slice(file,at,end-at);
        require(matches(t,0,"BDAT"));
        auto strings=slice(t,get(t,40),get(t,44));
        if(get(strings,1)!=hash(name)) continue;
        require(result.empty() && get(t,4)==0x3004 && get(t,8)==columns &&
                get(t,12)==count && get(t,16)==1 && get(t,36)==stride);
        require(get(t,24)==48 && 48+columns*3<=get(t,32) &&
                std::size_t(get(t,32))+count*stride<=get(t,40));
        auto defs=slice(t,48,columns*3);
        require(field<columns && defs[field*3]==2);
        // A known column name alone does not verify its byte offset.
        U32 length=0;
        for(U32 col=0;col<columns;++col){
            if(col==field) require(length==offset);
            if(name=="MNU_IconPc" && col>=1) require(defs[col*3]==2);
            switch(defs[col*3]){
            case 1: case 4: ++length; break;
            case 2: case 13: length+=2; break;
            case 7: case 9: case 11: length+=4; break;
            default: throw Invalid{};
            }
        }
        require(length==stride);
        if(!field_name.empty())
            require(get(strings,get<std::uint16_t>(defs,field*3+1))==hash(field_name));
        result=slice(t,get(t,32),std::size_t(count)*stride);
    }
    require(!result.empty());
    return result;
}
inline Portraits decode(Bytes people,Bytes icons,Bytes atlas){
    Portraits result;
    constexpr auto w=Portraits::width,h=Portraits::height,cell=Portraits::cell;
    constexpr unsigned cells=Portraits::cell_count;
    require(people.size()==result.members.size()*215 && icons.size()==39*12);
    require(atlas.size()>=4096+40 && matches(atlas,0,"LAHD") && get(atlas,4)==10003 &&
            get(atlas,44)==488 && get(atlas,488)==cells &&
            get(atlas,496)==w/cell && get(atlas,500)==h/cell);
    auto footer=atlas.last(40);
    require(matches(footer,36,"LBIM") && get(footer,32)==10001 &&
            get(footer,0)==atlas.size()-4096 && get(footer,4)==4096 &&
            get(footer,8)==w && get(footer,12)==h && get(footer,16)==1 &&
            get(footer,20)==1 && get(footer,24)==77);
    // Top BC7 mip only. The verified 960x1440 layout has 16 GOB
    // block height. Each 4x4 block occupies 16 consecutive bytes.
    auto tiled=slice(atlas,4096,atlas.size()-4096-40);
    result.bc7.resize(w*h);
    std::array<bool,cells> populated{};
    for(unsigned y=0;y<h/4;++y) for(unsigned x=0;x<w/4;++x){
        const auto block=(y/128)*(w/16)+x/4;
        const auto within=((y%128)/8)*512+(x&2)*128+(y&6)*32+(x&1)*32+(y&1)*16;
        const auto source=slice(tiled,block*8192+within,16);
        auto* dest=result.bc7.data()+(y*(w/4)+x)*16;
        std::memcpy(dest,source.data(),16);
        const auto col=x/(cell/4),row=y/(cell/4);
        auto* first=result.bc7.data()+(row*(cell/4)*(w/4)+col*(cell/4))*16;
        if(std::memcmp(first,dest,16)) populated[row*(w/cell)+col]=true;
    }
    std::uint64_t valid=0;
    for(unsigned index=0;index<cells;++index){
        if(!populated[index]) continue;
        const unsigned x=(index%(w/cell))*cell,y=(index/(w/cell))*cell;
        auto u=get<float>(atlas,548+index*28),v=get<float>(atlas,552+index*28);
        if(!(std::abs(u*w-(x+.5f))<.001f && std::abs(v*h-(y+.5f))<.001f)) continue;
        result.rectangles[index]={u,v,(x+cell-.5f)/w,(y+cell-.5f)/h};
        valid|=std::uint64_t{1}<<index;
    }
    // IconPcID is one-based. Cell zero is a valid default but denotes
    // an absent alternate in the other three MNU_IconPc columns.
    bool any=false;
    for(unsigned i=0;i<result.members.size();++i){
        auto key=get<std::uint16_t>(people,i*215+196);
        if(!key || key>icons.size()/12) continue;
        auto row=icons.subspan((key-1)*12,12);
        auto primary=get<std::uint16_t>(row,4);
        if(primary>=cells || !(valid & (std::uint64_t{1}<<primary))) continue;
        result.members[i]=result.rectangles[primary];
        result.allowed[i]=std::uint64_t{1}<<primary;
        for(unsigned offset=6;offset<12;offset+=2){
            auto index=get<std::uint16_t>(row,offset);
            if(index && index<cells)
                result.allowed[i]|=valid & (std::uint64_t{1}<<index);
        }
        any=true;
    }
    require(any);
    return result;
}
}

inline std::optional<Portraits> Portraits::load(const std::filesystem::path& romfs) noexcept {
    using namespace portrait_detail;
    try {
        require(romfs.is_absolute());
        Archive base(romfs/"bf3");
        auto people=base.extract("/bdat/sys.bdat");
        auto icons=base.extract("/bdat/mnu.bdat");
        constexpr auto name="/menu/image/icon_chara_battle.wilay";
        const auto expansion=romfs/"dlc04"/"bf3_dlc04";
        auto atlas=std::filesystem::exists(romfs/"dlc04"/"bf3_dlc04.arh")
                   ?Archive(expansion).extract(name):base.extract(name);
        return decode(rows(people,"CHR_PC",99,44,215,89,196,"IconPcID"),
                      rows(icons,"MNU_IconPc",5,39,12,1,4,""),atlas);
    } catch (...) {
        return {};
    }
}
}
