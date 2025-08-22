#include <cstddef>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <string>
#include <zlib.h>
#include <vector>
#include <openssl/sha.h>
#include <iomanip>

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

std::vector<unsigned char> compress_data(const std::vector<unsigned char>& input)
{
    uLongf compressed_size = compressBound(input.size());
    std::vector<unsigned char> output(compressed_size);

    if (compress(output.data(), &compressed_size, input.data(), input.size()) != Z_OK)
    {
        throw std::runtime_error("Compression failed");
    }

    output.resize(compressed_size);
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
                std::string file = blob.substr(2);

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
    else if (command == "hash-object")
    {
        try 
        {
            if (argc <= 3)
            {
                std::cerr << "Invalid argument\n";
                return EXIT_FAILURE;
            }

            std::string flag = argv[2];

            if (flag == "-w")
            {
                std::string path = argv[3];

                std::ifstream file(path);
                if (!file.is_open())
                {
                    std::cerr << "Can't open the file!\n";
                    return EXIT_FAILURE;
                }

                std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

                std::string blob_header = "blob " + std::to_string(data.size()) + '\0';
                std::string blob_data = blob_header + data;

                unsigned char hash[SHA_DIGEST_LENGTH];
                SHA1(reinterpret_cast<const unsigned char*>(blob_data.data()), blob_data.size(), hash);

                std::ostringstream oss;
                for (int i = 0; i < SHA_DIGEST_LENGTH; i++)
                {
                    oss << std::hex << std::setw(2) << std::setfill('0') << (int)hash[i];
                }
                std::string hexString = oss.str();
                std::string dir1 = hexString.substr(0, 2);
                std::string dir2 = hexString.substr(2);

                std::cout << hexString << std::endl;

                std::filesystem::create_directories(".git/objects/" + dir1);

                std::vector<unsigned char> compressed = compress_data(std::vector<unsigned char>(blob_data.begin(), blob_data.end()));

                std::ofstream out(".git/objects/" + dir1 + "/" + dir2, std::ios::binary);
                out.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());
            }
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << "\n";
            return EXIT_FAILURE;
        }
    }
    else if (command == "ls-tree")
    {
        try 
        {
            if (argc <= 3)
            {
                std::cerr << "Invalid argument\n";
                return EXIT_FAILURE;
            }

            std::string flag = argv[2];
            if (flag == "--name-only")
            {
                std::string tree_sha = argv[3];
                std::string dir = tree_sha.substr(0, 2);
                std::string file = tree_sha.substr(2);

                std::string path = ".git/objects/" + dir + "/" + file;

                std::ifstream objectFile(path, std::ios::binary);
                if (!objectFile)
                {
                    std::cerr << "Can't open the file!\n";
                    return EXIT_FAILURE;
                }

                std::vector<unsigned char> compressed((std::istreambuf_iterator<char>(objectFile)), std::istreambuf_iterator<char>());

                auto decompressed = decompress(compressed);

                std::string decompressedConcat(decompressed.begin(), decompressed.end());

                size_t header_end = decompressedConcat.find('\0');
                if (header_end == std::string::npos)
                {
                    std::cerr << "Invalid tree object format\n";
                    return EXIT_FAILURE;
                }

                std::string tree_data = decompressedConcat.substr(header_end + 1);

                size_t i = 0;
                while (i < tree_data.size())
                {
                    size_t space_pos = tree_data.find(' ', i);
                    if (space_pos == std::string::npos) break;

                    size_t null_pos = tree_data.find('\0', space_pos);
                    if (null_pos == std::string::npos) break;

                    std::string filename = tree_data.substr(space_pos + 1, null_pos - (space_pos + 1));
                    std::cout << filename << "\n";

                    i = null_pos + 1 + 20;
                }
            } 
        }
        catch (std::exception& e)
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
