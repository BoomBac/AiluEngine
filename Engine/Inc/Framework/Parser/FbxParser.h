#pragma once
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/AllocatorContainers.h"
#ifndef __FPX_PARSER_H__
#define __FPX_PARSER_H__
#include "Animation/Clip.h"
#include "Render/Mesh.h"
#include "fbxsdk.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Core/Containers/Queue.h"
#include "Framework/Interface/IParser.h"
#include <mutex>


namespace Ailu
{
    using Render::Mesh;
    using Render::SkeletonMesh;
    class AILU_API FbxParser : public IMeshParser
    {
    public:
        inline static constexpr u16 kMaxInfluenceBoneNum = 4;
        inline static bool s_validate_import = false;
        FbxParser();
        virtual ~FbxParser();
        static void SetValidateImportEnabled(bool enabled) { s_validate_import = enabled; }
        void Parser(const WString &sys_path, const MeshImportSetting &import_setting) final;
        const List<Ref<AnimationClip>> &GetAnimationClips() const final { return _loaded_anims; }
        Ref<SkeletonAsset> GetSkeletonAsset() const final { return _skeleton_asset; }
        void GetMeshes(List<Ref<Mesh>> &out_mesh) final
        {
            out_mesh = std::move(_loaded_meshes);
        }

    private:
        struct RawMeshData
        {
            HeapVector<Vector3f, EMemoryTag::kResource> _positions;
            HeapVector<Vector3f, EMemoryTag::kResource> _normals;
            HeapVector<Vector3f, EMemoryTag::kResource> _tangents;
            Vector<HeapVector<Vector2f, EMemoryTag::kResource>> _uvs;
            HeapVector<Vector4f, EMemoryTag::kResource> _bone_weights;
            HeapVector<Vector4D<u32>, EMemoryTag::kResource> _bone_indices;
        };
        void ParserImpl(WString sys_path);
        void ConfigureIOSettings();
        void DestroyCurrentScene();

        void ParserFbxNode(FbxNode *node, Queue<FbxNode *> &mesh_node, Queue<FbxNode *> &skeleton_node);
        void ParserSkeleton(FbxNode *node, Skeleton &sk);
        void BuildSkeletonBindPose(Queue<FbxNode *> mesh_nodes, Skeleton &sk);
        void BuildMeshBindTransform(FbxNode *node, SkeletonMesh *skeleton_mesh);
        bool ParserMesh(FbxNode *node, List<Ref<Mesh>> &loaded_meshes);
        bool ParserAnimation(Skeleton &sk);
        bool ParserAnimationStack(Skeleton &sk, fbxsdk::FbxAnimStack *anim_stack);
        bool ReadNormal(fbxsdk::FbxNode *node, HeapVector<Vector3f, EMemoryTag::kResource> &normals);
        bool ReadVertex(fbxsdk::FbxNode *node, HeapVector<Vector3f, EMemoryTag::kResource> &positions,
                        HeapVector<Vector4f, EMemoryTag::kResource> &weights, HeapVector<Vector4D<u32>, EMemoryTag::kResource> &bone_indices);
        bool ReadUVs(const fbxsdk::FbxMesh &fbx_mesh, Vector<HeapVector<Vector2f, EMemoryTag::kResource>> &uvs);
        bool ReadTangent(const fbxsdk::FbxMesh &fbx_mesh, HeapVector<Vector3f, EMemoryTag::kResource>& tangents);
        bool CalculateNormals(Mesh *mesh);
        bool CalculateTangant(Mesh *mesh);
        void GenerateIndexdMesh(RawMeshData* mesh_data,Mesh *out_mesh);
        void FillCameraArray(FbxScene *pScene, FbxArray<FbxNode *> &pCameraArray);
        void FillCameraArrayRecursive(FbxNode *pNode, FbxArray<FbxNode *> &pCameraArray);
        void FillPoseArray(FbxScene *pScene, FbxArray<FbxPose *> &pPoseArray);
        bool SetCurrentAnimStack(u16 index);

        void ParserSceneNodeRecursive(FbxNode *pNode, FbxAnimLayer *pAnimLayer);

    private:
        FbxScene *_p_cur_fbx_scene = nullptr;
        FbxManager *fbx_manager_ = nullptr;
        FbxIOSettings *fbx_ios_ = nullptr;
        FbxImporter *fbx_importer_ = nullptr;
        FbxAnimLayer *_p_fbx_anim_layer = nullptr;
        FbxArray<FbxPose *> _fbx_poses;
        FbxArray<FbxNode *> _fbx_cameras;
        FbxArray<FbxString *> _fbx_anim_stack_names;

        std::mutex _parser_lock;
        List<Ref<AnimationClip>> _loaded_anims;
        List<Ref<Mesh>> _loaded_meshes;
        WString _cur_file_sys_path;
        Skeleton _cur_skeleton;
        Ref<SkeletonAsset> _skeleton_asset;
        Map<u16, FbxAMatrix> _skeleton_bind_globals;
        Map<u16, FbxNode *> _skeleton_joint_nodes;
        MeshImportSetting _import_setting;
        Map<String, u64> _material_source_ids;
        bool _material_identity_failed = false;
        //Record the location and its corresponding control point index,
        //when the normal mapping method is control point, we need to get the normal based on this information to generate the index mesh
        Vector<u32> _positon_conrtol_index_mapper;
        Vector<u32> _positon_material_index_mapper;
        bool _b_normal_by_controlpoint = false;
        FbxTime _start_time;
        FbxTime _end_time;
        FbxAMatrix _cur_node_transform;
        inline static TimeMgr _time_mgr{};
    };
}// namespace Ailu


#endif// !FPX_PARSER_H__
