#include <iostream>
#include <filesystem>
#include <fstream>
#include <string>
#include <zlib.h>
#include <vector>

std::vector<unsigned char> decompress(const std::vector<unsigned char>& input)
{
    std::vector<unsigned char> output;
    output.resize(1024);

    z_stream strm{};
    strm.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(input.data()));
    strm.avail_in = input.size();

    if (inflateInit(&strm) != Z_OK)
    {
        throw std::runtime_error("initflateInit failed");
    }

    int ret;

    do 
    {
        if (strm.total_out >= output.size())
        {
            output.resize(output.size() * 2);
        }

        strm.next_out = output.data() + strm.total_out;
        strm.avail_out = output.size() - strm.total_out;

        ret = inflate(&strm, Z_NO_FLUSH);
        if (ret == Z_STREAM_ERROR || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR)
        {   
            inflateEnd(&strm);
            throw std::runtime_error("inflate failed");
        }
    } while (ret != Z_STREAM_END);

    output.resize(strm.total_out);
    inflateEnd(&strm);

    return output;
}

int main(int argc, char *argv[])
{
    std::cout << std::unitbuf;
    std::cerr << std::unitbuf;

    if (argc < 2) 
    {
        std::cerr << "No command provided.\n";
        return EXIT_FAILURE;
    }

    std::string command = argv[1];

    if (command == "init") 
    {
        try 
        {
            std::filesystem::create_directory(".git");
            std::filesystem::create_directory(".git/objects");
            std::filesystem::create_directory(".git/refs");

            std::ofstream headFile(".git/HEAD");
            if (headFile.is_open()) 
            {
                headFile << "ref: refs/heads/main\n";
                headFile.close();
            } 
            else 
            {
                std::cerr << "Failed to create .git/HEAD file.\n";
                return EXIT_FAILURE;
            }

            std::cout << "Initialized git directory\n";
        }
        catch (const std::filesystem::filesystem_error& e)
        {
            std::cerr << e.what() << '\n';
            return EXIT_FAILURE;
        }
    } 
    if (command == "cat-file")
    {
        try 
        {
            if (argc <= 3)
            {
                std::cerr << "Invalid argument\n";
                return EXIT_FAILURE;
            }

            std::string flag = argv[2];

            if (flag == "-p")
            {
                std::string blob = argv[3];
                std::string dir1 = blob.substr(0, 2);
                std::string file = blob.substr(2, blob.size());

                std::string directory = ".git/objects/" + dir1 + "/" + file;

                std::ifstream blobFile(directory, std::ios::binary);
                if (!blobFile)
                {
                    std::cerr << "Can't open the file!\n";
                    return EXIT_FAILURE;
                }
                
                std::vector<unsigned char> compressed((std::istreambuf_iterator<char>(blobFile)), std::istreambuf_iterator<char>());

                try 
                {      
                    auto decompressed = decompress(compressed);
                    std::string decompressedConcat(decompressed.begin(), decompressed.end());
                    size_t it = decompressedConcat.find('\0');

                    std::string result = decompressedConcat.substr(it + 1);
                    
                    std::cout << result; 
                }
                catch (const std::exception& e)
                {
                    std::cerr << e.what() << "\n";
                    return EXIT_FAILURE;
                }
            }

        }
        catch (const std::filesystem::filesystem_error& e)
        {
            std::cerr << e.what() << "\n";
            return EXIT_FAILURE;
        }
    }
    else 
    {
        std::cerr << "Unknown command " << command << '\n';
        return EXIT_FAILURE;
    }

    return EXIT_SUCCESS;
}
