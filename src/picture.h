// Frame NV12 atau P010 dari memori menjadi gambar berwarna untuk Dear ImGui. Warnanya dihitung GPU.
#pragma once
#include "share.h"

#include <d3d11.h>
#include <wrl/client.h>

#include <functional>
#include <vector>

class Picture11 {
public:
    Picture11(ID3D11Device*, ID3D11DeviceContext*);

    // `fill` mengisi head.bytes byte dan mengembalikan false kalau batal; gambar sebelumnya tetap dipakai.
    // `shown` = lebar tampilan dalam piksel layar: gambar yang jauh lebih besar dikecilkan dulu supaya garis halus tidak bergerigi.
    bool set(const ShareHead&, float shown, const std::function<bool(uint8_t*)>& fill);
    void clear();
    ID3D11ShaderResourceView* view() const { return view_.Get(); }
    float aspect() const { return aspect_; }   // sudah termasuk putaran

private:
    template <class T> using Ptr = Microsoft::WRL::ComPtr<T>;
    void draw(const ShareHead&, int quarter);

    ID3D11Device* device_;
    ID3D11DeviceContext* context_;
    Ptr<ID3D11VertexShader> corner_;
    Ptr<ID3D11PixelShader> color_;
    Ptr<ID3D11SamplerState> smooth_;
    Ptr<ID3D11Buffer> numbers_;
    Ptr<ID3D11Texture2D> planes_[2], out_;
    Ptr<ID3D11ShaderResourceView> planeViews_[2], view_;
    Ptr<ID3D11RenderTargetView> target_;
    std::vector<uint8_t> bytes_;
    int w_ = 0, h_ = 0, bits_ = 0, outW_ = 0, outH_ = 0;
    float aspect_ = 16.f / 9;
};
