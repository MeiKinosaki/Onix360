#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include "onix360/gpu/xenos_texture.hpp"

namespace onix360::gpu {

// Register-based vector shader IR used as the software execution target.
// This is deliberately not advertised as a native Xenos microcode decoder.
class XenosShaderProgram {
public:
    using Vec4=std::array<float,4>;
    enum class Opcode : std::uint8_t {
        Nop, Mov, Add, Mul, Mad, Min, Max, Dot3, Dot4, Reciprocal,
        ReciprocalSqrt, Saturate, Select, LoadConstant, TextureSample,
        Sub, CompareEqual, CompareGreater, Fraction, Floor, Truncate,
        ConditionalMove, Dot2Add, Exp2, Log2
    };
    struct Instruction {
        Opcode opcode{Opcode::Nop};
        std::uint8_t destination{}, source_a{}, source_b{}, source_c{};
        std::uint16_t constant_index{};
        std::uint8_t texture_slot{};
        std::array<std::uint8_t,4> swizzle{0,1,2,3};
        bool negate_a{false}, negate_b{false}, saturate{false};
        std::uint8_t write_mask{0x0F};
    };
    struct State {
        std::array<Vec4,128> registers{};
        std::array<Vec4,256> constants{};
        std::array<const XenosTexture*,16> textures{};
        std::array<XenosTexture::Sampler,16> samplers{};
        std::uint32_t instruction_pointer{0};
        std::uint32_t instruction_budget{4096};
    };
    [[nodiscard]] static bool execute(std::span<const Instruction> code,
        State& state,std::uint32_t entry,std::uint32_t count) noexcept {
        if(code.empty()||entry>=code.size()||count==0U||
           count>state.instruction_budget||count>65536U)return false;
        std::uint32_t pc=entry;
        for(std::uint32_t executed=0;executed<count;++executed){
            if(pc>=code.size())return false;
            const auto& ins=code[pc++];
            if(ins.destination>=state.registers.size()||
               ins.source_a>=state.registers.size()||
               ins.source_b>=state.registers.size()||
               ins.source_c>=state.registers.size()||
               (ins.write_mask&0xF0U)!=0U)return false;
            Vec4 a{},b{},c{},result{};
            for(std::size_t i=0;i<4U;++i){
                if(ins.swizzle[i]>=4U)return false;
                a[i]=state.registers[ins.source_a][ins.swizzle[i]];
                b[i]=state.registers[ins.source_b][ins.swizzle[i]];
                c[i]=state.registers[ins.source_c][ins.swizzle[i]];
                if(ins.negate_a)a[i]=-a[i];
                if(ins.negate_b)b[i]=-b[i];
            }
            switch(ins.opcode){
            case Opcode::Nop:continue;
            case Opcode::LoadConstant:
                if(ins.constant_index>=state.constants.size())return false;
                result=state.constants[ins.constant_index];
                break;
            case Opcode::TextureSample: {
                if(ins.texture_slot>=state.textures.size() ||
                   state.textures[ins.texture_slot]==nullptr)return false;
                if(!state.textures[ins.texture_slot]->sample(
                    a[0],a[1],b[0],state.samplers[ins.texture_slot],result))return false;
                break;
            }
            case Opcode::Mov:result=a;break;
            case Opcode::Add:for(int i=0;i<4;++i)result[i]=a[i]+b[i];break;
            case Opcode::Mul:for(int i=0;i<4;++i)result[i]=a[i]*b[i];break;
            case Opcode::Mad:for(int i=0;i<4;++i)result[i]=a[i]*b[i]+c[i];break;
            case Opcode::Min:for(int i=0;i<4;++i)result[i]=(std::min)(a[i],b[i]);break;
            case Opcode::Max:for(int i=0;i<4;++i)result[i]=(std::max)(a[i],b[i]);break;
            case Opcode::Dot3:{float d=0;for(int i=0;i<3;++i)d+=a[i]*b[i];result.fill(d);break;}
            case Opcode::Dot4:{float d=0;for(int i=0;i<4;++i)d+=a[i]*b[i];result.fill(d);break;}
            case Opcode::Reciprocal:for(int i=0;i<4;++i)result[i]=std::fabs(a[i])>1.0e-20F?1.0F/a[i]:0.0F;break;
            case Opcode::ReciprocalSqrt:for(int i=0;i<4;++i)result[i]=a[i]>0.0F?1.0F/std::sqrt(a[i]):0.0F;break;
            case Opcode::Saturate:for(int i=0;i<4;++i)result[i]=std::clamp(a[i],0.0F,1.0F);break;
            case Opcode::Select:for(int i=0;i<4;++i)result[i]=a[i]>=0.0F?b[i]:c[i];break;
            case Opcode::Sub:for(int i=0;i<4;++i)result[i]=a[i]-b[i];break;
            case Opcode::CompareEqual:for(int i=0;i<4;++i)result[i]=a[i]==b[i]?1.0F:0.0F;break;
            case Opcode::CompareGreater:for(int i=0;i<4;++i)result[i]=a[i]>b[i]?1.0F:0.0F;break;
            case Opcode::Fraction:for(int i=0;i<4;++i)result[i]=a[i]-std::floor(a[i]);break;
            case Opcode::Floor:for(int i=0;i<4;++i)result[i]=std::floor(a[i]);break;
            case Opcode::Truncate:for(int i=0;i<4;++i)result[i]=std::trunc(a[i]);break;
            case Opcode::ConditionalMove:
                for(int i=0;i<4;++i)result[i]=a[i]>=0.0F?b[i]:c[i];break;
            case Opcode::Dot2Add:{
                const float d=a[0]*b[0]+a[1]*b[1]+c[0];result.fill(d);break;}
            case Opcode::Exp2:for(int i=0;i<4;++i)result[i]=std::exp2(a[i]);break;
            case Opcode::Log2:for(int i=0;i<4;++i)
                result[i]=a[i]>0.0F?std::log2(a[i]):-126.0F;break;
            default:return false;
            }
            for(float value:result)if(!std::isfinite(value))return false;
            if(ins.saturate)for(float& value:result)value=std::clamp(value,0.0F,1.0F);
            for(std::size_t i=0;i<4U;++i)
                if((ins.write_mask&(1U<<i))!=0U)state.registers[ins.destination][i]=result[i];
        }
        state.instruction_pointer=pc;
        state.instruction_budget-=count;
        return true;
    }
};
} // namespace onix360::gpu
