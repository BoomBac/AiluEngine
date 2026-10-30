"""Exercise production Widget preview replay with CPU host doubles; no DX12/visual acceptance."""
import argparse
from pathlib import Path
import subprocess

HOST = r'''
#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
using f32 = float;
using u32 = uint32_t;
using u16 = uint16_t;
struct Vector2f {
    float x=0,y=0;
    Vector2f operator+(Vector2f b) const { return {x+b.x,y+b.y}; }
    Vector2f operator-(Vector2f b) const { return {x-b.x,y-b.y}; }
    Vector2f operator*(float b) const { return {x*b,y*b}; }
};
struct Vector3f { float x=0,y=0,z=0; };
struct Vector4f {
    float x=0,y=0,z=0,w=0;
    Vector2f xy,zw;
    Vector4f(float a=0,float b=0,float c=0,float d=0):x(a),y(b),z(c),w(d),xy{a,b},zw{c,d} {}
    Vector4f operator*(float b) const { return {x*b,y*b,z*b,w*b}; }
};
struct Rect {
    u16 left=0,top=0,width=0,height=0;
    Rect(u16 a=0,u16 b=0,u16 c=0,u16 d=0):left(a),top(b),width(c),height(d) {}
};
struct Window {};
struct Widget { Vector2f _position{100,200}; Vector2f size{200,100}; Vector2f GetSize() const { return size; } };
struct Node {
    u32 _vert_offset=0,_vert_num=0,_index_offset=0,_index_num=0;
    int* _mat=nullptr;
    int* _main_tex=nullptr;
    bool _is_custom_scissor=false;
    Rect _scissor;
    float _msdf_px_range=0;
    bool _is_backdrop_blur=false;
};
struct Block {
    std::vector<Node> _nodes;
    std::vector<Vector3f> _pos_buf=std::vector<Vector3f>(64);
    std::vector<Vector2f> _uv_buf=std::vector<Vector2f>(64);
    std::vector<Vector4f> _color_buf=std::vector<Vector4f>(64),_rect_buf=_color_buf,_corner_radius_buf=_color_buf,_border_thickness_buf=_color_buf;
    std::vector<u32> _index_buf=std::vector<u32>(96);
    u32 verts=0,indices=0;
    bool CanAppend(u32 v,u32 i) const { return v+verts<=64 && i+indices<=96; }
    u32 CurrentVertNum() const { return verts; }
    u32 CurrentIndexNum() const { return indices; }
    void AppendNode(u32 v,u32 i,int* mat,int* tex,Rect scissor,float range) {
        _nodes.push_back({verts,v,indices,i,mat,tex,true,scissor,range,false}); verts+=v; indices+=i;
    }
};
struct UIRenderer {
    struct Entry { const Widget* _widget; bool _cache_built; std::vector<Block*> _cpu_blocks; };
    std::vector<Entry> _widget_drawer_blocks;
    Block output;
    Block* GetAvailableWindowBlock(Window*,u32,u32) { return &output; }
    bool DrawWindowWidgetPreview(Window*,const Widget*,Vector4f);
};
'''
CHECKS = r'''
int main() {
    Window window;
    Widget widget;
    UIRenderer renderer;
    assert(!renderer.DrawWindowWidgetPreview(&window,&widget,{10,20,100,50}));
    Block source;
    int mat=1, tex=2;
    source._nodes.push_back({4,4,6,6,&mat,&tex,true,{120,210,280,280},4,false});
    for (u32 i=0;i<4;++i) {
        source._pos_buf[4+i]={100.f+(i%2)*200.f,200.f+(i/2)*100.f,0};
        source._rect_buf[4+i]={100,200,200,100};
        source._corner_radius_buf[4+i]={8,8,8,8};
        source._border_thickness_buf[4+i]={2,2,2,2};
    }
    const u32 indices[]={4,5,6,5,7,6};
    std::copy(indices,indices+6,source._index_buf.begin()+6);
    renderer._widget_drawer_blocks.push_back({&widget,true,{&source}});
    renderer.output.AppendNode(4,6,nullptr,nullptr,{},0);
    assert(renderer.DrawWindowWidgetPreview(&window,&widget,{10,20,100,100}));
    assert(renderer.output.verts==8 && renderer.output.indices==12);
    const auto& node=renderer.output._nodes.back();
    assert(node._mat==&mat && node._main_tex==&tex && node._msdf_px_range==4);
    assert(node._scissor.left==20 && node._scissor.top==50 && node._scissor.width==100 && node._scissor.height==85);
    assert(renderer.output._pos_buf[4].x==10 && renderer.output._pos_buf[4].y==45);
    assert(renderer.output._pos_buf[7].x==110 && renderer.output._pos_buf[7].y==95);
    assert(renderer.output._rect_buf[4].z==100 && renderer.output._rect_buf[4].w==50);
    assert(renderer.output._corner_radius_buf[4].x==4 && renderer.output._border_thickness_buf[4].x==1);
    for (u32 i=0;i<6;++i) assert(renderer.output._index_buf[6+i]==indices[i]);
    assert(source._pos_buf[4].x==100 && source._rect_buf[4].z==200 && source._index_buf[6]==4);
    source._nodes[0]._is_backdrop_blur=true;
    assert(!renderer.DrawWindowWidgetPreview(&window,&widget,{10,20,100,100}));
    source._nodes[0]._is_backdrop_blur=false;
    source._nodes[0]._scissor={0,0,50,50};
    assert(!renderer.DrawWindowWidgetPreview(&window,&widget,{10,20,100,100}));
    assert(!renderer.DrawWindowWidgetPreview(nullptr,&widget,{10,20,100,100}));
    assert(!renderer.DrawWindowWidgetPreview(&window,&widget,{10,20,0,100}));
    std::cout << "PASS production replay: letterbox, source scissor, index rebase, SDF scale, material/texture identity, source immutability, empty/backdrop guards\n";
}
'''

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--vcvars', type=Path, required=True)
    args = parser.parse_args()
    source = (Path(__file__).resolve().parents[1] / 'Engine/Src/UI/UIRenderer.cpp').read_text(encoding='utf-8-sig')
    start = source.index('        bool UIRenderer::DrawWindowWidgetPreview(')
    end = source.index('        void UIRenderer::DrawWindowShadow(', start)
    args.output.mkdir(parents=True, exist_ok=False)
    (args.output / 'preview.cpp').write_text(HOST + source[start:end] + CHECKS)
    command = args.output / 'run.cmd'
    command.write_text(f'@echo off\ncall "{args.vcvars}" >nul\ncl /nologo /std:c++20 /EHsc preview.cpp /Fe:preview.exe\nexit /b %errorlevel%\n')
    subprocess.run(['cmd.exe', '/c', str(command)], cwd=args.output, check=True)
    subprocess.run([str(args.output / 'preview.exe')], cwd=args.output, check=True)

if __name__ == '__main__':
    main()
