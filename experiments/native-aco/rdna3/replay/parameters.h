#pragma once
// Same NGX parameter types and signed/unsigned conversions as the reference replay host.
struct Parameters final : NGXParameter {
    using Value=std::variant<unsigned long long,float,double,unsigned,int,ID3D11Resource*,ID3D12Resource*,void*>;
    std::map<std::string,Value> values;
    template<class T> NGXResult get(const char* key,T* out) const {
        auto it=values.find(key);
        if (it==values.end()) return NGX_FAIL_INVALID_PARAMETER;
        if (auto value=std::get_if<T>(&it->second)) { *out=*value; return NGX_SUCCESS; }
        if constexpr(std::is_same_v<T,int>) {
            if (auto value=std::get_if<unsigned>(&it->second)) { *out=int(*value); return NGX_SUCCESS; }
        }
        if constexpr(std::is_same_v<T,unsigned>) {
            if (auto value=std::get_if<int>(&it->second)) { *out=unsigned(*value); return NGX_SUCCESS; }
        }
        return NGX_FAIL_INVALID_PARAMETER;
    }
#define FIELD(T) void Set(const char* key,T val) override { values.insert_or_assign(key,val); } \
    NGXResult Get(const char* key,T* out) const override { return get(key,out); }
    FIELD(unsigned long long) FIELD(float) FIELD(double) FIELD(unsigned) FIELD(int)
    FIELD(ID3D11Resource*) FIELD(ID3D12Resource*) FIELD(void*)
#undef FIELD
    void Reset() override { values.clear(); }
};
