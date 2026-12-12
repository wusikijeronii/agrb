#include <acul/io/fs/file.hpp>
#include <acul/io/fs/path.hpp>
#include <acul/io/stdio.hpp>
#include <acul/memory/shared_ptr.hpp>
#include <acul/string/utils.hpp>
#include <acul/utility.hpp>
#include <agrb/agrb.hpp>
#include <agrb/pipeline.hpp>
#include <args.hxx>
#include <umbf/umbf.hpp>
#include <umbf/version.h>

namespace
{
    struct config
    {
        acul::string input_dir;
        acul::string output_file;
        int compression = 5;
    };

    acul::string get_stem(const acul::string &file_name) { return acul::fs::replace_extension(file_name, ""); }

    struct shader_entry
    {
        u64 id;
        acul::string path;
    };

    bool parse_args(int argc, char **argv, config &cfg)
    {
        args::ArgumentParser parser("Shaders to UMBF library packer", "");
        args::HelpFlag help(parser, "help", "Display this help menu", {'h', "help"});
        args::ValueFlag<std::string> input(parser, "dir", "Input directory with *.spv files", {'i', "input"});
        args::ValueFlag<std::string> output(parser, "file", "Output umbf library file (*.umlib)", {'o', "output"});
        args::ValueFlag<int> compression(parser, "level", "Compression level [0..22]", {'c', "compression"});

        try
        {
            parser.ParseCLI(argc, argv);
        }
        catch (const args::Help &)
        {
            acul::printf("%s", parser.Help().c_str());
            return false;
        }
        catch (const args::ParseError &e)
        {
            acul::fprintf(stderr, "%s\n%s", e.what(), parser.Help().c_str());
            return false;
        }
        catch (const args::ValidationError &e)
        {
            acul::fprintf(stderr, "%s\n%s", e.what(), parser.Help().c_str());
            return false;
        }

        if (!input || !output)
        {
            acul::fprintf(stderr, "Both --input and --output are required\n%s", parser.Help().c_str());
            return false;
        }

        cfg.input_dir = args::get(input).c_str();
        cfg.output_file = args::get(output).c_str();
        if (compression) cfg.compression = args::get(compression);

        if (cfg.compression < 0 || cfg.compression > 22)
        {
            acul::fprintf(stderr, "Compression must be in range [0..22]\n");
            return false;
        }

        return true;
    }

    bool collect_entries(const acul::string &input_dir, acul::vector<shader_entry> &entries)
    {
        auto files = acul::fs::list_files(input_dir);
        const auto &lr = files.result();
        if (!lr.success())
        {
            acul::fprintf(stderr, "Failed to list files in '%s' (error=0x%016llx)\n", input_dir.c_str(),
                          static_cast<unsigned long long>(static_cast<u64>(lr)));
            return false;
        }

        acul::hashset<u64> unique_ids;
        for (const auto &path : files)
        {
            if (acul::fs::get_extension(path) != ".spv") continue;

            const acul::string file_name = acul::fs::get_filename(path);
            const acul::string stem = get_stem(file_name);
            const char *cursor = stem.c_str();
            unsigned long long parsed = 0;
            if (!acul::stoull_hex(cursor, parsed) || *cursor != '\0')
            {
                acul::fprintf(stderr, "Skipping '%s': filename stem must be final hex shader ID\n", file_name.c_str());
                continue;
            }
            const u64 id = static_cast<u64>(parsed);

            if (!unique_ids.insert(id).second)
            {
                acul::fprintf(stderr, "Duplicate shader id 0x%016llX from '%s'\n", static_cast<unsigned long long>(id),
                              file_name.c_str());
                return false;
            }

            entries.push_back({id, path});
        }
        return true;
    }
} // namespace

int main(int argc, char **argv)
{
    config cfg;
    if (!parse_args(argc, argv, cfg)) return 2;

    agrb::init_library();

    acul::vector<shader_entry> entries;
    if (!collect_entries(cfg.input_dir, entries))
    {
        agrb::destroy_library();
        return 2;
    }

    if (entries.empty())
    {
        acul::fprintf(stderr, "No .spv files found in '%s'\n", cfg.input_dir.c_str());
        agrb::destroy_library();
        return 2;
    }

    acul::vector<acul::shared_ptr<agrb::shader_block>> shader_blocks;

    for (const auto &entry : entries)
    {
        acul::vector<char> bytes;
        if (!acul::fs::read_binary(entry.path, bytes))
        {
            acul::fprintf(stderr, "Failed to read shader binary '%s'\n", entry.path.c_str());
            agrb::destroy_library();
            return 2;
        }

        auto block = acul::make_shared<agrb::shader_block>();
        block->id = entry.id;
        block->code = acul::move(bytes);

        shader_blocks.push_back(acul::move(block));
    }

    umbf::header header;
    header.vendor_sign = UMBF_VENDOR_ID;
    header.vendor_version = UMBF_VERSION;
    header.spec_version = UMBF_VERSION;
    header.type_sign = umbf::sign_block::format::raw;

    umbf::registry::hashmap_resolver resolver;
    resolver.block_streams.emplace(static_cast<u32>(AGRB_TYPE_ID_SHADER), &agrb::streams::shader);
    resolver.block_streams.emplace(static_cast<u32>(AGRB_SIGN_ID_SHADER), &agrb::streams::shader);
    umbf::insert_default_segment_codecs(resolver);
    umbf::registry::resolver = &resolver;

    umbf::write_descriptor file;
    const auto create_result = umbf::create_write_descriptor(cfg.output_file, header, file, cfg.compression);
    if (!create_result.success())
    {
        acul::fprintf(stderr, "failed to create umbf file '%s'\n", cfg.output_file.c_str());
        agrb::destroy_library();
        return 2;
    }
    if (cfg.compression > 0) file.default_segment_signature = UMBF_SEGMENT_COMPRESSED;
    for (const auto &block : shader_blocks) umbf::add_block(file, block.get());

    const bool ok = umbf::finalize_file(file);

    agrb::destroy_library();

    if (!ok)
    {
        acul::fprintf(stderr, "Failed to save umbf file '%s'\n", cfg.output_file.c_str());
        return 2;
    }

    acul::printf("Packed %zu shaders into %s\n", static_cast<size_t>(entries.size()), cfg.output_file.c_str());
    return 0;
}
