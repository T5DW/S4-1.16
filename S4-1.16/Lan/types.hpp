#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <functional>
namespace s4 {
enum class netadrtype_t { NA_BAD, NA_LOOPBACK, NA_IP, NA_BROADCAST, NA_RAW };
struct netadr_t {
    netadrtype_t type_ = netadrtype_t::NA_BAD;
    std::array<std::uint8_t,4> ip_{};
    std::uint16_t port_ = 0;
    std::string to_string_type_ignorant() const;
};
struct msg_t { std::uint8_t* data_ = nullptr; int max_size_ = 0; int cur_size_ = 0; };
}
namespace network {
inline bool are_addresses_equal(const s4::netadr_t& a,const s4::netadr_t& b) {
    const auto valid=[](s4::netadrtype_t t){return t==s4::netadrtype_t::NA_IP||t==s4::netadrtype_t::NA_RAW||t==s4::netadrtype_t::NA_BROADCAST;};
    if(a.type_==s4::netadrtype_t::NA_LOOPBACK||b.type_==s4::netadrtype_t::NA_LOOPBACK)
        return a.type_==b.type_ && a.port_==b.port_;
    return ((valid(a.type_)&&valid(b.type_))||a.type_==b.type_)&&a.ip_==b.ip_&&a.port_==b.port_;
}
}
namespace s4 {
inline bool operator==(const s4::netadr_t& a,const s4::netadr_t& b){return network::are_addresses_equal(a,b);}
inline bool operator!=(const s4::netadr_t& a,const s4::netadr_t& b){return !(a==b);}
}
namespace std {
template<> struct hash<s4::netadr_t> {
    std::size_t operator()(const s4::netadr_t& a) const noexcept {
        std::uint32_t ip=0;std::memcpy(&ip,a.ip_.data(),4);
        if(a.type_==s4::netadrtype_t::NA_LOOPBACK) ip=0;
        return hash<std::uint32_t>{}(ip) ^ (hash<std::uint16_t>{}(a.port_)<<1);
    }
};
}
