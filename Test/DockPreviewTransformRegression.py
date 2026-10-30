"""CPU regression for production Dock placement, engine rotation math and window draw pooling."""
import argparse
from pathlib import Path
import subprocess

HOST = r'''
#include "Framework/Math/ALMath.hpp"
#include "Framework/Core/SmartPtr.h"
#include <array>
#include <cassert>
#include <iostream>
#include <unordered_map>
using namespace Ailu;
using namespace Ailu::Math;
struct Window {};
struct Material {};
namespace Render { using Material = ::Material; }
struct DrawerBlock {
    Ref<Material> _mat;
    u32 capacity=0,verts=0,indices=0;
    Matrix4x4f _window_transform=Matrix4x4f::Identity();
    u32 _window_draw_group=0;
    DrawerBlock(Ref<Material> mat,u32 size):_mat(mat),capacity(size) {}
    u32 CurrentVertNum() const { return verts; }
    bool CanAppend(u32 v,u32 i) const { return verts+v<=capacity && indices+i<=capacity; }
    void Append() { ++verts; ++indices; }
};
#define AL_NEW(type, ...) new type(__VA_ARGS__)
struct UIRenderer {
    u32 _frame_index=0,_window_draw_group=0;
    Matrix4x4f _window_draw_transform=Matrix4x4f::Identity();
    Ref<Material> _default_material=std::make_shared<Material>();
    Ref<Material> _shadow_material=std::make_shared<Material>();
    std::array<std::unordered_map<Window*,std::vector<DrawerBlock*>>,3> _window_drawer_blocks;
    std::unordered_map<Window*,u32> _window_block_indices;
    void SetWindowDrawTransform(const Matrix4x4f&);
    DrawerBlock* GetAvailableWindowBlock(Window*,u32,u32,Material* = nullptr);
    void ResetFrame() {
        _window_draw_group=0; _window_draw_transform=Matrix4x4f::Identity(); _window_block_indices.clear();
        for(auto& pair:_window_drawer_blocks[0]) for(auto* b:pair.second) b->verts=b->indices=0;
    }
    ~UIRenderer() { for(auto& frame:_window_drawer_blocks) for(auto& pair:frame) for(auto* b:pair.second) delete b; }
};
'''
CHECKS = r'''
bool Near(float a,float b) { return std::abs(a-b)<0.002f; }
int main() {
    const auto cancel_rect=DockCancelDropRect({40,50},{300,200},34);
    assert(cancel_rect.x==40 && cancel_rect.y==50 && cancel_rect.z==300 && cancel_rect.w==34);
    const auto small_cancel=DockCancelDropRect({0,0},{80,16},32);
    assert(small_cancel.z==80 && small_cancel.w==16);
    constexpr f32 angle=-0.0436332313f;
    const Vector2f size{340,140},viewport{1600,900};
    const Vector2f rotated_size{size.x*std::cos(angle)-size.y*std::sin(angle),-size.x*std::sin(angle)+size.y*std::cos(angle)};
    auto bounds=[&](Vector2f cursor) {
        const auto pos=PlaceDockPreview(cursor,size,viewport,angle);
        return Vector4f{pos-(rotated_size-size)*0.5f,rotated_size};
    };
    auto center=bounds({500,400});
    assert(Near(center.x,524) && Near(center.y,424));
    auto edge=bounds({1590,890});
    assert(Near(edge.x+edge.z,1566) && Near(edge.y+edge.w,866));
    for(int y=0;y<=900;y+=29) for(int x=0;x<=1600;x+=37) {
        const auto rect=bounds({float(x),float(y)});
        assert(rect.x>=3.99f && rect.y>=3.99f && rect.x+rect.z<=1596.01f && rect.y+rect.w<=896.01f);
        assert(x<=rect.x-23.99f || x>=rect.x+rect.z+23.99f || y<=rect.y-23.99f || y>=rect.y+rect.w+23.99f);
    }
    const Vector2f card_pos=PlaceDockPreview({500,400},size,viewport,angle);
    const auto transform=CardTransform(card_pos,size);
    Vector3f pivot{card_pos+size*0.5f,0},mapped_pivot=pivot;
    TransformCoord(mapped_pivot,transform);
    assert(Near(pivot.x,mapped_pivot.x) && Near(pivot.y,mapped_pivot.y));
    Vector3f tl{card_pos,0},tr{card_pos+Vector2f{size.x,0},0};
    TransformCoord(tl,transform); TransformCoord(tr,transform);
    assert(tr.y<tl.y && Near(tr.y-tl.y,size.x*std::sin(angle)));
    const Rect scissor=TransformWindowScissor({100,200,300,300},transform,{0,0},{1600,900});
    for(Vector3f corner:{Vector3f{100,200,0},Vector3f{300,200,0},Vector3f{100,300,0},Vector3f{300,300,0}}) {
        TransformCoord(corner,transform);
        assert(corner.x>=scissor.left && corner.x<=scissor.width && corner.y>=scissor.top && corner.y<=scissor.height);
    }
    UIRenderer renderer; Window window;
    for(int frame=0;frame<120;++frame) {
        renderer.ResetFrame();
        auto* target=renderer.GetAvailableWindowBlock(&window,1,1); target->Append();
        auto varied_transform=transform*MatrixTranslation(float(frame),0,0);
        renderer.SetWindowDrawTransform(varied_transform);
        auto* shadow=renderer.GetAvailableWindowBlock(&window,1,1,renderer._shadow_material.get()); shadow->Append();
        auto* card=renderer.GetAvailableWindowBlock(&window,1,1); card->Append();
        renderer.SetWindowDrawTransform(Matrix4x4f::Identity());
        auto* hint=renderer.GetAvailableWindowBlock(&window,1,1); hint->Append();
        assert(target!=card && target!=hint && card!=hint);
        assert(target->_window_transform==Matrix4x4f::Identity());
        assert(shadow->_window_transform==varied_transform && card->_window_transform==varied_transform);
        assert(hint->_window_transform==Matrix4x4f::Identity());
        const auto& pool=renderer._window_drawer_blocks[0][&window];
        assert(pool.size()==4 && pool[0]==target && pool[1]==shadow && pool[2]==card && pool[3]==hint);
    }
    std::cout << "PASS cursor gap/edge flip across viewport grid, actual engine pivot/tilt math, transformed scissors, paint order, transform isolation and 120-frame pool reuse\n";
}
'''

def Extract(source, marker):
    start = source.index(marker)
    opening = source.index('{', start)
    depth, end = 1, opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--vcvars', type=Path, required=True)
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[1]
    dock = (root / 'Editor/Src/Dock/DockManager.cpp').read_text(encoding='utf-8-sig')
    renderer = (root / 'Engine/Src/UI/UIRenderer.cpp').read_text(encoding='utf-8-sig')
    placement = Extract(dock, 'Vector2f PlaceDockPreview(') + Extract(dock, 'Vector4f DockCancelDropRect(')
    pivot = dock[dock.index('            const Vector2f pivot = card_pos'):dock.index('            renderer->SetWindowDrawTransform(card_transform);')]
    transform = 'Matrix4x4f CardTransform(Vector2f card_pos, Vector2f card_size) { constexpr f32 kPreviewTilt=-0.0436332313f;\n' + pivot + 'return card_transform; }\n'
    scissor = Extract(renderer, 'Rect TransformWindowScissor(')
    methods = Extract(renderer, 'void UIRenderer::SetWindowDrawTransform(') + Extract(renderer, 'DrawerBlock *UIRenderer::GetAvailableWindowBlock(')
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'transform.cpp').write_text(HOST + placement + transform + scissor + methods + CHECKS)
    command = args.output / 'run.cmd'
    command.write_text(f'@echo off\ncall "{args.vcvars}" >nul\ncl /nologo /std:c++20 /EHsc /I"{root / "Engine/Inc"}" transform.cpp "{root / "Engine/Src/Framework/Math/TransformMath.cpp"}" /Fe:transform.exe\nexit /b %errorlevel%\n')
    subprocess.run(['cmd.exe', '/c', str(command)], cwd=args.output, check=True)
    subprocess.run([str(args.output / 'transform.exe')], cwd=args.output, check=True)

if __name__ == '__main__':
    main()
