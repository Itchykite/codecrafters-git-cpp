#include <cinttypes>
#include <cstddef>
#include <iostream>
#include <filesystem>
#include <fstream>
#include <string>
#include <zlib.h>
#include <vector>
#include <openssl/sha.h>
#include <iomanip>
#include <algorithm>
#include <ctime>
#include <curl/curl.h>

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

std::string sha1_to_hex(const unsigned char* hash)
{
    std::ostringstream oss;
    for (int i = 0; i < 20; i++)
        oss << std::hex << std::setw(2) << std::setfill('0') << (int)hash[i];

    return oss.str();
}

std::string write_blob(const std::filesystem::path& file_path) 
{
    std::ifstream file(file_path, std::ios::binary);
    std::string data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::string header = "blob " + std::to_string(data.size()) + '\0';
    std::string store = header + data;

    unsigned char hash[20];
    SHA1(reinterpret_cast<const unsigned char*>(store.c_str()), store.size(), hash);
    std::string hex_hash = sha1_to_hex(hash);

    std::vector<unsigned char> compressed = compress_data({store.begin(), store.end()});
    std::filesystem::path object_path = ".git/objects/" + hex_hash.substr(0,2) + "/" + hex_hash.substr(2);
    std::filesystem::create_directories(object_path.parent_path());
    std::ofstream obj_file(object_path, std::ios::binary);
    obj_file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());

    return hex_hash;
}

std::string write_tree(const std::filesystem::path& path) 
{
    struct Entry 
    {
        std::string mode;
        std::string name;
        std::vector<unsigned char> sha_bin;
    };
    std::vector<Entry> entries;

    for (auto& entry : std::filesystem::directory_iterator(path)) 
    {
        if (entry.path().filename() == ".git") continue;

        if (entry.is_regular_file()) 
        {
            std::string sha_hex = write_blob(entry.path());
            std::vector<unsigned char> sha_bin;
            for (size_t i = 0; i < 40; i += 2)
                sha_bin.push_back(std::stoi(sha_hex.substr(i, 2), nullptr, 16));
            entries.push_back({"100644", entry.path().filename().string(), sha_bin});
        } 
        else if (entry.is_directory()) 
        {
            std::string sha_hex = write_tree(entry.path());
            std::vector<unsigned char> sha_bin;
            for (size_t i = 0; i < 40; i += 2)
                sha_bin.push_back(std::stoi(sha_hex.substr(i, 2), nullptr, 16));
            entries.push_back({"40000", entry.path().filename().string(), sha_bin});
        }
    }

    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) 
    {
        return a.name < b.name;
    });

    std::string tree_content;
    for (const auto& e : entries) 
    {
        tree_content += e.mode + " " + e.name + '\0';
        tree_content.insert(tree_content.end(), e.sha_bin.begin(), e.sha_bin.end());
    }

    std::string header = "tree " + std::to_string(tree_content.size()) + '\0';
    std::string store = header + tree_content;

    unsigned char hash[20];
    SHA1(reinterpret_cast<const unsigned char*>(store.c_str()), store.size(), hash);
    std::string hex_hash = sha1_to_hex(hash);

    std::vector<unsigned char> compressed = compress_data({store.begin(), store.end()});
    std::filesystem::path object_path = ".git/objects/" + hex_hash.substr(0,2) + "/" + hex_hash.substr(2);
    std::filesystem::create_directories(object_path.parent_path());
    std::ofstream obj_file(object_path, std::ios::binary);
    obj_file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());

    return hex_hash;
}

size_t WriteCallback(void* contents, size_t size, size_t nmemb, std::string* s)
{
    size_t total = size * nmemb;
    s->append((char*)contents, total);
    return total;
}

void extract_packfile_from_sideband(const std::string& response, const std::string& filename) 
{
    std::ofstream out(filename, std::ios::binary);
    size_t i = 0;
    while (i + 4 <= response.size()) 
    {
        std::string len_str = response.substr(i, 4);
        int pkt_len = std::stoi(len_str, nullptr, 16);
        if (pkt_len == 0) break; 
        if (i + pkt_len > response.size()) break;
        char band = response[i + 4];

        if (band == 1) 
            out.write(response.data() + i + 5, pkt_len - 5);
        i += pkt_len;
    }
    out.close();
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
    else if (command == "write-tree")
    {
        try 
        {
            std::string hash = write_tree(".");
            std::cout << hash;
        } 
        catch (std::exception& e)
        {
            std::cerr << e.what() << "\n";
            return EXIT_FAILURE;
        }
    }
    else if (command == "commit-tree")
    {
        try 
        {
            std::string flag = argv[3];
            if (flag == "-m")
            {
                if (argc <= 4)
                {
                    std::cerr << "Invalid argument\n";
                    std::cerr << "Try: ./your_program.sh commit-tree <tree_sha> -m <message>\n";
                    return 0;
                }
                std::string tree_sha = argv[2];
                std::string message = argv[4];

                std::ostringstream commit; 
                commit << "tree " << tree_sha << "\n";
                commit << "author " << "You you@example.com\n";
                commit << "committer " << "You you@example.com\n";
                commit << "\n";
                commit << message;

                unsigned char hash[SHA_DIGEST_LENGTH];
                SHA1(reinterpret_cast<const unsigned char*>(commit.str().c_str()), commit.str().size(), hash);
                std::string hex_hash = sha1_to_hex(hash);

                std::vector<unsigned char> compressed = compress_data({commit.str().begin(), commit.str().end()});
                std::filesystem::path object_path = ".git/objects/" + hex_hash.substr(0,2) + "/" + hex_hash.substr(2);
                std::filesystem::create_directories(object_path.parent_path());
                std::ofstream obj_file(object_path, std::ios::binary);
                obj_file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());

                std::cout << hex_hash << "\n";
            }
            else if(flag == "-p")
            {
                if (argc <= 6)
                {
                    std::cerr << "Invalid argument\n";
                    std::cerr << "Try: ./your_program.sh commit-tree <tree_sha> -p <commit-sha> -m <message>\n";
                    return 0;
                }
                std::string tree_sha = argv[2];
                std::string commit_flag = argv[5];
                std::string commit_sha = argv[4];

                if (commit_flag != "-m")
                {
                    std::cerr << "Invalid flag\n";
                    std::cerr << "Try: ./your_program.sh commit-tree <tree_sha> -p <commit-sha> -m <message>\n";
                    return EXIT_FAILURE;
                }

                std::string message = argv[6];

                std::ostringstream commit; 
                commit << "tree " << tree_sha << "\n";
                commit << "parent " << commit_sha << "\n";
                commit << "author You <you@example.com> " << std::time(nullptr) << " +0000\n";
                commit << "committer You <you@example.com> " << std::time(nullptr) << " +0000\n";
                commit << "\n";
                commit << message << "\n";

                std::string commit_body = commit.str();
                std::string header = "commit " + std::to_string(commit_body.size()) + '\0';
                std::string store = header + commit_body;                unsigned char hash[SHA_DIGEST_LENGTH];

                SHA1(reinterpret_cast<const unsigned char*>(store.c_str()), store.size(), hash);
                std::string hex_hash = sha1_to_hex(hash);

                std::vector<unsigned char> compressed = compress_data({store.begin(), store.end()});
                std::filesystem::path object_path = ".git/objects/" + hex_hash.substr(0,2) + "/" + hex_hash.substr(2);
                std::filesystem::create_directories(object_path.parent_path());
                std::ofstream obj_file(object_path, std::ios::binary);
                obj_file.write(reinterpret_cast<const char*>(compressed.data()), compressed.size());

                std::cout << hex_hash << "\n";
            }
            else 
            {
                std::cerr << "Invalid argument\n";
                return EXIT_FAILURE;
            }
        }
        catch (std::exception& e)
        {
            std::cerr << e.what() << "\n";
            return EXIT_FAILURE;
        }
    }
    else if (command == "clone")
    {
        try 
        {
            if (argc < 4 || argv[2] == nullptr) 
            {
                std::cerr << "Invalid argument\n";
                return EXIT_FAILURE;
            }

            CURL* curl = curl_easy_init(); 
            if (!curl) return EXIT_FAILURE;

            std::string git_url = argv[2];
            std::string dir = argv[3];

            if (git_url.empty() || dir.empty())
            { 
                std::cerr << "Invalid argument: string is empty\n";
                return EXIT_FAILURE;
            }
            
            if (git_url.find(".git") == std::string::npos)
            {
                git_url += ".git";
            }
            
            std::string clone_url = git_url + "/info/refs?service=git-upload-pack";

            std::string result;
            curl_easy_setopt(curl, CURLOPT_URL, clone_url.c_str());
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result);

            CURLcode res = curl_easy_perform(curl);
            curl_easy_cleanup(curl);

            if (res != CURLE_OK)
            {
                std::cerr << "Curl failed: " << curl_easy_strerror(res) << "\n";
                return EXIT_FAILURE;
            }

            size_t pos = result.find(" refs/heads/main");
            std::string sha;
            if (pos != std::string::npos && pos >= 40)
            {
                sha = result.substr(pos - 40, 40);
                std::cout << sha << "\n";
            }
            else 
            {
                std::cerr << "Failed to find commit SHA\n";
                return EXIT_FAILURE;
            }

            auto pkt_line = [](const std::string& payload)
            {
                std::ostringstream oss;
                oss << std::setw(4) << std::setfill('0') << std::hex << (payload.size() + 4) << payload;
                return oss.str();
            };

            std::string want_line = "want " + sha + " multi_ack_detailed side-band-64k thin-pack ofs-delta agent=git/2.0.0\n";
            std::string done_line = "done\n";
            std::string post_url = git_url + "/git-upload-pack";
            std::string body = pkt_line(want_line) + "0000" + pkt_line(done_line);

            curl = curl_easy_init();
            std::string post_result;
            curl_easy_setopt(curl, CURLOPT_URL, post_url.c_str());
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, body.size());
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &post_result);

            struct curl_slist *headers = NULL;
            headers = curl_slist_append(headers, "Content-Type: application/x-git-upload-pack-request");
            headers = curl_slist_append(headers, "Accept: application/x-git-upload-pack-result");
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

            res = curl_easy_perform(curl);
            curl_easy_cleanup(curl);
            curl_slist_free_all(headers);

            if (res != CURLE_OK)
            {
                std::cerr << "Curl POST failed: " << curl_easy_strerror(res) << "\n";
                return EXIT_FAILURE;
            }

            std::filesystem::create_directory(dir);
            extract_packfile_from_sideband(post_result, dir + "/received.pack");
                        
            std::string git_dir = "git unpack-objects < " + dir + "/received.pack"; 
            FILE* pipe = popen(git_dir.c_str(), "r");
            if (!pipe)
            {
                std::cerr << "popen failed\n";
            }
            else 
            {
                char buffer[128];
                while (fgets(buffer, sizeof(buffer), pipe) != nullptr) 
                {
                    std::cout << buffer;
                }
                int ret = pclose(pipe);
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
