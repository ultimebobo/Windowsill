// Export bounded source-only material features using exactly the same implementation as the renderer.
#include "windows/ApertureMaterialFeatures.h"
#include <filesystem>
#include <fstream>
#include <iostream>

// Read complete native evidence and reject truncated captures.
template <class T> void Read(std::istream& input, T* destination, std::size_t count)
{
    if (!input.read(reinterpret_cast<char*>(destination), count * sizeof(T)))
    {
        throw std::runtime_error("Truncated aperture evidence");
    }
}

// Convert a native source capture into packed material features without reading any reference mask.
int main(int argc, char** argv)
{
    try
    {
        if (argc != 3 && argc != 4)
        {
            throw std::runtime_error("Usage: WindowsillApertureAnalysis <capture> <output> [--features]");
        }
        std::ifstream input(std::filesystem::u8path(argv[1]), std::ios::binary);
        unsigned header[4];
        Read(input, header, 4);
        const unsigned width = header[0], height = header[1];
        if (header[3] != sizeof(ws::ApertureFeature) || !width || !height ||
            std::size_t(width) * height > 1048576)
        {
            throw std::runtime_error("Invalid aperture evidence dimensions");
        }
        std::vector<ws::ApertureFeature> features(std::size_t(width) * height);
        Read(input, features.data(), features.size());
        unsigned dimensions[2];
        Read(input, dimensions, 2);
        if (dimensions[0] != width || dimensions[1] != height)
        {
            throw std::runtime_error("Inconsistent seed dimensions");
        }
        std::vector<std::uint8_t> seed(features.size());
        Read(input, seed.data(), seed.size());
        std::ofstream output(std::filesystem::u8path(argv[2]), std::ios::binary);
        if (argc == 4 && std::string_view(argv[3]) != "--features")
        {
            throw std::runtime_error("Unknown extraction mode");
        }
        const auto descriptors = ws::MakeApertureMaterialFeatures(features, seed, width, height, header[2]);
        const unsigned descriptorHeader[]{width, height, ws::apertureDescriptorCount,
                                          ws::apertureDescriptorVersion};
        output.write(reinterpret_cast<const char*>(descriptorHeader), sizeof(descriptorHeader));
        output.write(reinterpret_cast<const char*>(descriptors.data()),
                     descriptors.size() * sizeof(ws::ApertureDescriptor));
        if (!output)
        {
            throw std::runtime_error("Cannot write material features");
        }
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
