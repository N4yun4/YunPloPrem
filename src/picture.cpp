#include "picture.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>
#include <vector>

namespace {

constexpr char kShader[] = R"(
cbuffer Numbers : register(b0) { float4 toRgb[3]; float4 turn; float4 shift; };
Texture2D luma : register(t0);
Texture2D chroma : register(t1);
SamplerState smooth : register(s0);
void corner(uint i : SV_VertexID, out float4 pos : SV_Position, out float2 uv : TEXCOORD0) {
    uv = float2((i << 1) & 2, i & 2);
    pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 color(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 c = uv - .5;
    uv = float2(dot(turn.xy, c), dot(turn.zw, c)) + .5;
    // Sampel warna 4:2:0 menempel di piksel kiri, jadi bacanya digeser seperempat piksel warna.
    float4 v = float4(luma.Sample(smooth, uv).r, chroma.Sample(smooth, uv + shift.xy).rg, 1);
    return float4(saturate(float3(dot(toRgb[0], v), dot(toRgb[1], v), dot(toRgb[2], v))), 1);
}
)";

struct Numbers { float toRgb[3][4], turn[4], shift[4]; };

void need(HRESULT r) { if (FAILED(r)) throw std::runtime_error(std::format("Gambar pratinjau tidak bisa dibuat (kode {:#x}).", unsigned(r))); }

}  // namespace

Picture11::Picture11(ID3D11Device* d, ID3D11DeviceContext* c) : device_(d), context_(c) {
    auto compile = [](const char* entry, const char* model) {
        Ptr<ID3DBlob> code, why;
        need(D3DCompile(kShader, sizeof kShader - 1, nullptr, nullptr, nullptr, entry, model, 0, 0, &code, &why));
        return code;
    };
    const auto vs = compile("corner", "vs_4_0"), ps = compile("color", "ps_4_0");
    need(d->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &corner_));
    need(d->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &color_));
    CD3D11_SAMPLER_DESC s{CD3D11_DEFAULT()};
    need(d->CreateSamplerState(&s, &smooth_));
    const CD3D11_BUFFER_DESC b(sizeof(Numbers), D3D11_BIND_CONSTANT_BUFFER);
    need(d->CreateBuffer(&b, nullptr, &numbers_));
}

void Picture11::clear() {
    view_.Reset();
    target_.Reset();
    out_.Reset();
    outW_ = outH_ = 0;
}

bool Picture11::set(const ShareHead& h, float shown, const std::function<bool(uint8_t*)>& fill) {
    bytes_.resize(size_t(h.bytes));
    if (!fill(bytes_.data())) return false;
    const UINT unit = h.bits == 8 ? 1 : 2;
    if (w_ != h.width || h_ != h.height || bits_ != h.bits) {
        for (int i = 0; i < 2; ++i) {
            const DXGI_FORMAT f = i ? (unit == 1 ? DXGI_FORMAT_R8G8_UNORM : DXGI_FORMAT_R16G16_UNORM) : (unit == 1 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R16_UNORM);
            const CD3D11_TEXTURE2D_DESC d(f, UINT(h.width >> i), UINT(h.height >> i), 1, 1, D3D11_BIND_SHADER_RESOURCE);
            need(device_->CreateTexture2D(&d, nullptr, planes_[i].ReleaseAndGetAddressOf()));
            need(device_->CreateShaderResourceView(planes_[i].Get(), nullptr, planeViews_[i].ReleaseAndGetAddressOf()));
        }
        w_ = h.width; h_ = h.height; bits_ = h.bits;
    }
    const UINT pitch = UINT(h.width) * unit;
    context_->UpdateSubresource(planes_[0].Get(), 0, nullptr, bytes_.data(), pitch, 0);
    context_->UpdateSubresource(planes_[1].Get(), 0, nullptr, bytes_.data() + size_t(pitch) * size_t(h.height), pitch, 0);

    const int quarter = ((h.rotation + 45) / 90) % 4;
    int w = (quarter % 2) ? h.height : h.width, t = (quarter % 2) ? h.width : h.height;
    aspect_ = float(w) / float(t) * float((quarter % 2) ? 1 / h.pixel : h.pixel);
    for (; float(w) >= 2 * shown && w > 64 && t > 64; w /= 2, t /= 2) {}
    if (w != outW_ || t != outH_ || !view_) {
        const CD3D11_TEXTURE2D_DESC d(DXGI_FORMAT_R8G8B8A8_UNORM, UINT(w), UINT(t), 1, 1, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
        need(device_->CreateTexture2D(&d, nullptr, out_.ReleaseAndGetAddressOf()));
        need(device_->CreateRenderTargetView(out_.Get(), nullptr, target_.ReleaseAndGetAddressOf()));
        need(device_->CreateShaderResourceView(out_.Get(), nullptr, view_.ReleaseAndGetAddressOf()));
        outW_ = w; outH_ = t;
    }
    draw(h, quarter);
    return true;
}

void Picture11::draw(const ShareHead& h, int quarter) {
    // Nilai dibaca sebagai 0..1; `unit` mengubahnya ke satuan 8 bit (10 bit disimpan di 10 bit teratas).
    const double kr = h.red, kb = h.blue, kg = 1 - kr - kb;
    const double unit = h.bits == 8 ? 255 : h.fullRange ? 65535. / 64 * 255 / 1023 : 65535. / 256, middle = h.bits == 8 || !h.fullRange ? 128 : 512. * 255 / 1023;
    const double black = h.fullRange ? 0 : 16, y = (h.fullRange ? 1. : 255. / 219) / 255, c = (h.fullRange ? 1. : 255. / 224) / 255;
    const double red = 2 * (1 - kr) * c, blue = 2 * (1 - kb) * c, gb = -kb * blue / kg, gr = -kr * red / kg;
    Numbers n{};
    const double rows[3][3] = {{y, 0, red}, {y, gb, gr}, {y, blue, 0}};
    for (int i = 0; i < 3; ++i) {
        for (int k = 0; k < 3; ++k) n.toRgb[i][k] = float(rows[i][k] * unit);
        n.toRgb[i][3] = float(-rows[i][0] * black - (rows[i][1] + rows[i][2]) * middle);
    }
    constexpr float turns[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
    std::copy(turns[quarter], turns[quarter] + 4, n.turn);
    n.shift[0] = .25f / float(h.width / 2);
    context_->UpdateSubresource(numbers_.Get(), 0, nullptr, &n, 0, 0);

    ID3D11DeviceContext& g = *context_;
    const CD3D11_VIEWPORT area(0.f, 0.f, float(outW_), float(outH_));
    ID3D11ShaderResourceView* views[] = {planeViews_[0].Get(), planeViews_[1].Get()};
    g.OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
    g.OMSetBlendState(nullptr, nullptr, 0xffffffff);
    g.OMSetDepthStencilState(nullptr, 0);
    g.RSSetState(nullptr);
    g.RSSetViewports(1, &area);
    g.IASetInputLayout(nullptr);
    g.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g.VSSetShader(corner_.Get(), nullptr, 0);
    g.GSSetShader(nullptr, nullptr, 0);
    g.PSSetShader(color_.Get(), nullptr, 0);
    g.PSSetConstantBuffers(0, 1, numbers_.GetAddressOf());
    g.PSSetSamplers(0, 1, smooth_.GetAddressOf());
    g.PSSetShaderResources(0, 2, views);
    g.Draw(3, 0);
    ID3D11ShaderResourceView* none[] = {nullptr, nullptr};
    ID3D11RenderTargetView* off = nullptr;
    g.PSSetShaderResources(0, 2, none);
    g.OMSetRenderTargets(1, &off, nullptr);
}
