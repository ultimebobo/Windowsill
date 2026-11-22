// Compile optimized HLSL during the build and embed bytecode in a self-contained C++ header.
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

// Compile every requested entry point, failing the build on shader errors or incomplete output.
int main(int argc, char** argv)
{
    try
    {
        if (argc < 6 || (argc - 4) % 2 != 0)
        {
            throw std::runtime_error(
                "Usage: ShaderCompiler source output namespace entry profile [entry profile ...]");
        }
        std::ifstream input(argv[1], std::ios::binary);
        if (!input)
        {
            throw std::runtime_error("Cannot read shader source");
        }
        const std::string source{std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{}};
        const std::filesystem::path outputPath{argv[2]};
        std::filesystem::create_directories(outputPath.parent_path());
        std::ofstream output(outputPath, std::ios::binary | std::ios::trunc);
        output.exceptions(std::ios::failbit | std::ios::badbit);
        output << "// Optimized shader bytecode generated from HLSL; do not edit.\n#pragma once\n\nnamespace "
                  "ws::"
               << argv[3] << "\n{\n";
        for (int argument = 4; argument < argc; argument += 2)
        {
            Microsoft::WRL::ComPtr<ID3DBlob> code, errors;
            const auto result = D3DCompile(
                source.data(), source.size(), argv[1], nullptr, nullptr, argv[argument], argv[argument + 1],
                D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
            if (FAILED(result))
            {
                if (errors)
                {
                    std::cerr << static_cast<const char*>(errors->GetBufferPointer());
                }
                throw std::runtime_error(std::string("Shader compilation failed: ") + argv[argument]);
            }
            output << "inline constexpr unsigned char " << argv[argument] << "[] = {";
            const auto* bytes = static_cast<const unsigned char*>(code->GetBufferPointer());
            for (std::size_t index = 0; index < code->GetBufferSize(); ++index)
            {
                if (index % 16 == 0)
                {
                    output << "\n    ";
                }
                output << "0x" << std::hex << std::setw(2) << std::setfill('0')
                       << static_cast<unsigned>(bytes[index]) << ", ";
            }
            output << "\n};\n";
        }
        output << "}\n";
        output.close();
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        // A failed command must not leave a header that a later build can mistake for complete output.
        if (argc >= 3)
        {
            std::error_code ignored;
            std::filesystem::remove(argv[2], ignored);
        }
        return 1;
    }
}
