#include "Assets/VolumeTextureFile.h"
#include <Imath/half.h>
#include <openvdb/openvdb.h>
#include <openvdb/io/File.h>
#include <iostream>

namespace
{
    template<typename File>
    void OpenForImport(File &file)
    {
        // Earlier OpenVDB builds can expose a delayed-loading switch; newer releases may only provide open().
        if constexpr (requires { file.open(false); })
            file.open(false);
        else
            file.open();
    }

    int Convert(const std::filesystem::path &input, const std::filesystem::path &output)
    {
        using namespace Ailu::VolumeTextureFile;
        std::error_code ec;
        const auto size = std::filesystem::file_size(input, ec);
        if (ec || size == 0 || size > 128u * 1024u * 1024u)
            throw std::runtime_error("VDB file is unreadable, empty or above 128 MiB");
        if (std::filesystem::exists(output, ec) || ec)
            throw std::runtime_error("output must be a new file");

        openvdb::initialize();
        // OpenVDB io::File takes a narrow filename. Round-trip or reject rather than substitute a path.
        const auto name = input.string();
        if (std::filesystem::path(name) != input)
            throw std::runtime_error("input path does not round-trip the OpenVDB filename encoding");
        openvdb::io::File file(name);
        OpenForImport(file);
        std::size_t matching = 0;
        const auto grids = file.readAllGridMetadata();
        for (const auto &grid : *grids)
            if (grid && grid->getName() == "density")
                ++matching;
        if (matching != 1)
            throw std::runtime_error("VDB requires exactly one grid named density");
        auto grid = openvdb::gridPtrCast<openvdb::FloatGrid>(file.readGrid("density"));
        file.close();
        if (!grid || grid->getGridClass() == openvdb::GRID_LEVEL_SET)
            throw std::runtime_error("density must be a FloatGrid and not a level set");
        if (grid->background() != 0.0f)
            throw std::runtime_error("density must have a zero sparse background");
        if (!grid->transform().isLinear())
            throw std::runtime_error("non-affine VDB transforms are not supported");
        // Some OpenVDB versions exclude malformed or inactive values from the active bounds.
        // Validate represented values before cropping, rather than silently dropping invalid stored density.
        for (auto it = grid->cbeginValueAll(); it; ++it)
        {
            const float value = *it;
            if (!std::isfinite(value) || value < 0.0f || value > 65504.0f)
                throw std::runtime_error("density must be finite, nonnegative and representable as R16_FLOAT");
        }
        const auto bounds = grid->evalActiveVoxelBoundingBox();
        if (bounds.empty())
            throw std::runtime_error("density grid has no active voxels");
        Metadata meta;
        for (int axis = 0; axis != 3; ++axis)
        {
            const auto first = bounds.min()[axis], last = bounds.max()[axis];
            const auto count = static_cast<std::int64_t>(last) - static_cast<std::int64_t>(first) + 1;
            if (count <= 0 || count > kMaxDimension)
                throw std::runtime_error("active density dimensions exceed the 256-voxel-per-axis budget");
            meta._size[axis] = static_cast<std::uint32_t>(count);
            meta._source_index_min[axis] = first;
        }

        const openvdb::Vec3d index(meta._source_index_min[0], meta._source_index_min[1], meta._source_index_min[2]);
        const auto origin = grid->indexToWorld(index);
        std::array<openvdb::Vec3d, 3> basis{openvdb::Vec3d(1,0,0), openvdb::Vec3d(0,1,0), openvdb::Vec3d(0,0,1)};
        for (auto &axis : basis)
            axis = grid->indexToWorld(index + axis) - origin;
        for (unsigned row = 0; row != 3; ++row)
        {
            for (unsigned col = 0; col != 3; ++col)
                meta._source_world_from_local_index[row * 4 + col] = basis[col][row];
            meta._source_world_from_local_index[row * 4 + 3] = origin[row];
        }
        if (!Valid(meta))
            throw std::runtime_error("density affine transform is not finite and invertible");

        std::vector<std::uint16_t> half;
        half.reserve(static_cast<std::size_t>(VoxelCount(meta)));
        auto access = grid->getConstAccessor();
        for (std::uint32_t z = 0; z != meta._size[2]; ++z)
            for (std::uint32_t y = 0; y != meta._size[1]; ++y)
                for (std::uint32_t x = 0; x != meta._size[0]; ++x)
                {
                    const openvdb::Coord coord(meta._source_index_min[0] + static_cast<int>(x),
                                              meta._source_index_min[1] + static_cast<int>(y),
                                              meta._source_index_min[2] + static_cast<int>(z));
                    const float value = access.getValue(coord);
                    if (!std::isfinite(value) || value < 0.0f || value > 65504.0f)
                        throw std::runtime_error("density must be finite, nonnegative and representable as R16_FLOAT");
                    half.push_back(Imath::half(value == 0.0f ? 0.0f : value).bits());
                }
        if (!Write(output, meta, half))
        {
            std::filesystem::remove(output, ec);
            throw std::runtime_error("failed to write volume texture");
        }
        return 0;
    }

    template<typename Char>
    int Entry(int count, Char **args)
    {
        if (count != 3)
        {
            std::cerr << "usage: AiluVdbConvert <input.vdb> <new-output.ailuvolume>\n";
            return 2;
        }
        try { return Convert(args[1], args[2]); }
        catch (const std::exception &exception)
        {
            std::cerr << exception.what() << '\n';
            return 3;
        }
    }
}

#ifdef _WIN32
int wmain(int argc, wchar_t **argv) { return Entry(argc, argv); }
#else
int main(int argc, char **argv) { return Entry(argc, argv); }
#endif
