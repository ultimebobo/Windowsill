#pragma once
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstring>

namespace ws
{
// Classify the actual loaded material, including replacers. No asset names or
// atlas coordinates belong here. Alpha is deliberately ignored: Skyrim also
// uses it for specularity and other material data on opaque windows.
inline constexpr const char* textureApertureSource = R"HLSL(
Texture2D<float4> Color : register(t0);
Texture2D<float4> Normals : register(t1);
RWTexture2D<float> Mask : register(u0);
SamplerState PointClamp : register(s0);
cbuffer Options : register(b0) {uint HasNormal, SRGB;float2 Padding;};
float3 Authored(float3 c) {
  return SRGB?lerp(c*12.92,1.055*pow(max(c,0),1.0/2.4)-0.055,step(0.0031308,c)):c;
}
float3 At(float2 uv){return Authored(Color.SampleLevel(PointClamp,uv,0).rgb);}
float Light(float3 c){return dot(c,float3(.2126,.7152,.0722));}
[numthreads(8,8,1)]
void MakeMask(uint3 id:SV_DispatchThreadID) {
  uint w,h;Mask.GetDimensions(w,h);if(id.x>=w||id.y>=h)return;
  float2 uv=(id.xy+.5)/float2(w,h);
  uint cw,ch;Color.GetDimensions(cw,ch);
  float2 texel=1.0/float2(cw,ch);
  float3 c=At(uv);
  float value=Light(c),high=max(c.r,max(c.g,c.b)),low=min(c.r,min(c.g,c.b));
  float chroma=(high-low)/max(high,.001);
  float coverage=1;
  // Black leading and gutters remain opaque. Relative contrast also catches
  // narrow dark strokes on bright glass without a fixed glass brightness.
  float nearby=value;
  [unroll]for(int i=0;i<4;++i){
    float2 axis=i<2?float2(i?1:-1,0):float2(0,i==2?-1:1);
    nearby=max(nearby,Light(At(uv+axis*texel*2)));
  }
  coverage*=smoothstep(.04,.065,value)*smoothstep(.35,.6,value/max(nearby,.001));
  if(HasNormal){
    // Beveled frames/leading bend the normal more than the pane surface.
    // Work in authored normal space, independently of glass color or alpha.
    uint nw,nh;Normals.GetDimensions(nw,nh);float2 nt=2.0/float2(nw,nh);
    float2 mean=0;float square=0;
    [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x){
      float2 n=Normals.SampleLevel(PointClamp,uv+float2(x,y)*nt,0).xy*2-1;
      mean+=n;square+=dot(n,n);
    }
    mean/=9;
    float rough=sqrt(max(0,square/9-dot(mean,mean)));
    coverage*=1-smoothstep(.32,.55,length(mean));
    coverage*=1-smoothstep(.3,.46,rough);
    // Neutral panes and smooth saturated stained glass are separable from
    // most warm wood and green stone. Intermediate colors remain uncertain.
    float neutral=1-smoothstep(.06,.15,chroma);
    float stained=smoothstep(.3,.5,chroma)*(1-smoothstep(.22,.34,rough));
    coverage*=max(neutral,stained);
  }else{
    // Without normal evidence, use a conservative neutral-glass selector.
    coverage*=1-smoothstep(.12,.25,chroma);
  }
  // Atlas padding is often a repeated, non-black flat color. Recognize it
  // from the texture border, rather than assuming a particular background.
  // A uniform glass texture remains usable: require different interior color.
  float3 border=At(float2(0,0));uint same=0;
  [unroll]for(uint k=0;k<8;++k){
    float2 p=k<4?float2((k+.5)/4,0):float2((k-4+.5)/4,1);
    same+=all(abs(At(p)-border)<.012)?1:0;
  }
  uint different=0;
  [unroll]for(uint j=0;j<4;++j)
    different+=any(abs(At(float2((j%2+.5)/2,(j/2+.5)/2))-border)>.04)?1:0;
  if(same>=6&&different>0&&all(abs(c-border)<.012))coverage=0;
  Mask[id.xy]=saturate(coverage);
}
)HLSL";

inline HRESULT CompileTextureAperture(ID3DBlob** code, ID3DBlob** errors)
{
    return D3DCompile(textureApertureSource, std::strlen(textureApertureSource),
                      "Windowsill texture aperture", nullptr, nullptr, "MakeMask", "cs_5_0",
                      D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, code, errors);
}

// Call only inside the renderer's isolated state, before setting draw state.
// The SRV's exposed mip and dimensions are respected, including streamed views.
inline HRESULT MakeTextureAperture(ID3D11Device* device, ID3D11DeviceContext* context,
                                   ID3D11ComputeShader* shader, ID3D11ShaderResourceView* diffuse,
                                   ID3D11ShaderResourceView* normal, bool srgb,
                                   ID3D11ShaderResourceView** output)
{
    using Microsoft::WRL::ComPtr;
    *output = nullptr;
    if (!diffuse || !shader)
    {
        return E_INVALIDARG;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    diffuse->GetDesc(&view);
    if (view.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
    {
        return E_INVALIDARG;
    }
    ComPtr<ID3D11Resource> resource;
    diffuse->GetResource(&resource);
    ComPtr<ID3D11Texture2D> source;
    auto hr = resource.As(&source);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    const auto mip = std::min(view.Texture2D.MostDetailedMip, 31u);
    unsigned w = std::max(1u, desc.Width >> mip), h = std::max(1u, desc.Height >> mip);
    const float scale = std::min(1.f, 1024.f / std::max(w, h));
    desc = {};
    desc.Width = std::max(1u, static_cast<unsigned>(w * scale));
    desc.Height = std::max(1u, static_cast<unsigned>(h * scale));
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8_UNORM;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
    ComPtr<ID3D11Texture2D> texture;
    hr = device->CreateTexture2D(&desc, nullptr, &texture);
    if (FAILED(hr))
    {
        return hr;
    }
    ComPtr<ID3D11UnorderedAccessView> target;
    hr = device->CreateUnorderedAccessView(texture.Get(), nullptr, &target);
    if (FAILED(hr))
    {
        return hr;
    }
    ComPtr<ID3D11ShaderResourceView> result;
    hr = device->CreateShaderResourceView(texture.Get(), nullptr, &result);
    if (FAILED(hr))
    {
        return hr;
    }
    const unsigned options[]{normal ? 1u : 0u, srgb ? 1u : 0u, 0, 0};
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(options);
    cb.Usage = D3D11_USAGE_IMMUTABLE;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    D3D11_SUBRESOURCE_DATA init{options, 0, 0};
    ComPtr<ID3D11Buffer> constants;
    hr = device->CreateBuffer(&cb, &init, &constants);
    if (FAILED(hr))
    {
        return hr;
    }
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    hr = device->CreateSamplerState(&sampling, &sampler);
    if (FAILED(hr))
    {
        return hr;
    }
    context->CSSetShader(shader, nullptr, 0);
    auto* buffer = constants.Get();
    context->CSSetConstantBuffers(0, 1, &buffer);
    auto* point = sampler.Get();
    context->CSSetSamplers(0, 1, &point);
    ID3D11ShaderResourceView* inputs[]{diffuse, normal};
    context->CSSetShaderResources(0, 2, inputs);
    auto* uav = target.Get();
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
    uav = nullptr;
    context->CSSetUnorderedAccessViews(0, 1, &uav, nullptr);
    inputs[0] = inputs[1] = nullptr;
    context->CSSetShaderResources(0, 2, inputs);
    context->CSSetShader(nullptr, nullptr, 0);
    *output = result.Detach();
    return S_OK;
}
} // namespace ws
