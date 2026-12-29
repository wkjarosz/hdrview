//
// Copyright (C) Wojciech Jarosz. All rights reserved.
// Use of this source code is governed by a BSD-style license that can
// be found in the LICENSE.txt file.
//

#include "image_loader.h"
#include "app.h"
#include "colorspace.h"
#include "common.h"
#include "fonts.h"
#include "image.h"
#include "imgui_ext.h"
#include "timer.h"
#include <cmath>
#include <fstream>
#include <hello_imgui/dpi_aware.h>
#include <miniz.h>
#include <optional>

#include "imageio/dds.h"
#include "imageio/exr.h"
#include "imageio/heif.h"
#include "imageio/j2k.h"
#include "imageio/jpg.h"
#include "imageio/jxl.h"
#include "imageio/pfm.h"
#include "imageio/png.h"
#include "imageio/psd.h"
#include "imageio/qoi.h"
#include "imageio/raw.h"
#include "imageio/stb.h"
#include "imageio/streams.h"
#include "imageio/tiff.h"
#include "imageio/uhdr.h"
#include "imageio/webp.h"

using namespace std;
namespace fs = std::filesystem;

static ImageLoadOptions s_opts;
static constexpr size_t g_max_recent = 15;

struct LoaderEntry
{
    std::string                                                                                              name;
    std::function<bool(std::istream &, std::string_view, const ImageLoadOptions &, std::vector<ImagePtr> &)> try_load;
    bool enabled = true;
};

static std::vector<LoaderEntry> default_loaders()
{
    return {
        {"openexr",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_exr_image(is, filename))
             {
                 spdlog::info("Loading '{}' using OpenEXR loader...", filename);
                 out = load_exr_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#if HDRVIEW_ENABLE_LIBUHDR
        {"libultrahdr",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_uhdr_image(is))
             {
                 spdlog::info("Loading '{}' using UltraHDR loader...", filename);
                 out = load_uhdr_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_LIBJPEG
        {"libjpg",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_jpg_image(is))
             {
                 spdlog::info("Loading '{}' using libjpg loader...", filename);
                 out = load_jpg_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
        {"qoi",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &, std::vector<ImagePtr> &out)
         {
             if (is_qoi_image(is))
             {
                 spdlog::info("Loading '{}' using qoi loader...", filename);
                 out = load_qoi_image(is, filename);
                 return true;
             }
             return false;
         }},
#if HDRVIEW_ENABLE_LIBJXL
        {"libjxl",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_jxl_image(is))
             {
                 spdlog::info("Loading '{}' using libjxl loader...", filename);
                 out = load_jxl_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_J2K
        {"openjpeg",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_j2k_image(is))
             {
                 spdlog::info("Loading '{}' using OpenJPEG loader...", filename);
                 out = load_j2k_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
        {"dds",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_dds_image(is))
             {
                 spdlog::info("Loading '{}' using dds loader...", filename);
                 out = load_dds_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#if HDRVIEW_ENABLE_LIBHEIF
        {"libheif",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_heif_image(is))
             {
                 spdlog::info("Loading '{}' using libheif loader...", filename);
                 out = load_heif_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_LIBPNG
        {"libpng",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_png_image(is))
             {
                 spdlog::info("Loading '{}' using libpng loader...", filename);
                 out = load_png_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_LIBWEBP
        {"libwebp",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_webp_image(is))
             {
                 spdlog::info("Loading '{}' using libwebp loader...", filename);
                 out = load_webp_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_LIBRAW
        {"libraw",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_raw_image(is))
             {
                 spdlog::info("Loading '{}' using libraw loader...", filename);
                 out = load_raw_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
#if HDRVIEW_ENABLE_LIBTIFF
        {"libtiff",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_tiff_image(is))
             {
                 spdlog::info("Loading '{}' using libtiff loader...", filename);
                 out = load_tiff_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
#endif
        // before stb_image, which reads every PSD but the 32-bit ones
        {"psd",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_float_psd_image(is))
             {
                 spdlog::info("Loading '{}' using PSD loader...", filename);
                 out = load_float_psd_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
        {"stb",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &opts, std::vector<ImagePtr> &out)
         {
             if (is_stb_image(is))
             {
                 spdlog::info("Loading '{}' using stb loader...", filename);
                 out = load_stb_image(is, filename, opts);
                 return true;
             }
             return false;
         }},
        {"pfm",
         [](std::istream &is, std::string_view filename, const ImageLoadOptions &, std::vector<ImagePtr> &out)
         {
             if (is_pfm_image(is))
             {
                 spdlog::info("Loading '{}' using pfm loader...", filename);
                 out = load_pfm_image(is, filename);
                 return true;
             }
             return false;
         }},
    };
}

// Initialize g_loaders with the default order
static std::vector<LoaderEntry> g_loaders = default_loaders();

struct BackgroundImageLoader::PendingImages
{
    string                  filename;
    ThreadPool::TaskTracker computation;
    vector<ImagePtr>        images;
    bool                    add_to_recent;         ///< Whether to add the loaded images to the recent files list
    bool                    should_select = false; ///< Whether to select the first loaded image
    ImagePtr                to_replace = nullptr;  ///< If not null, this image will be replaced with the loaded images
    PendingImages(const string &f, std::optional<string_view> buffer, const fs::path &path, ImageLoadOptions opts,
                  bool recent = true, bool should_select = false, ImagePtr to_replace = nullptr) :
        filename(f), add_to_recent(recent), should_select(should_select), to_replace(to_replace)
    {
        computation = do_async(
            // give the async thread its own copy of the buffer, if there is one; its presence determines whether
            // we read the bytes or the path
            [this, buffer_str = buffer ? std::optional<string>{string(*buffer)} : std::nullopt, path, opts]()
            {
                fs::file_time_type last_modified = fs::file_time_type::clock::now();
                if (!buffer_str)
                {
                    std::error_code ec;
                    if (!fs::exists(path, ec) || ec)
                    {
                        spdlog::error("File '{}' doesn't exist.", path.u8string());
                        return;
                    }

                    try
                    {
                        last_modified = fs::last_write_time(path);
                    }
                    catch (...)
                    {
                    }

                    if (FileIStream is{path})
                        images = load_image(is, path.u8string(), opts);
                    else
                    {
                        spdlog::error("File '{}' doesn't exist.", path.u8string());
                        return;
                    }
                }
                else if (buffer_str->empty())
                {
                    // a zero-byte zip entry, or a download that returned nothing; the path is a display
                    // name, not something on disk
                    spdlog::error("'{}' is empty.", path.u8string());
                    return;
                }
                else
                {
                    SpanIStream is{*buffer_str};
                    images = load_image(is, path.u8string(), opts);
                }

                for (auto &img : images)
                {
                    img->last_modified = last_modified;
                    img->path          = path;
                }
            });
    }
};

string BackgroundImageLoader::recent_file(int index) const
{
    int idx = int(m_recent_files.size()) - 1 - index;
    return (idx >= 0 && idx < int(m_recent_files.size())) ? m_recent_files[idx] : string{};
}

void BackgroundImageLoader::add_recent_file(const string &f)
{
    auto it = std::find(m_recent_files.begin(), m_recent_files.end(), f);
    if (it != m_recent_files.end())
        m_recent_files.erase(it);

    m_recent_files.push_back(f);
    if (m_recent_files.size() > g_max_recent)
        m_recent_files.erase(m_recent_files.begin(), m_recent_files.end() - g_max_recent);
}

void BackgroundImageLoader::remove_recent_file(const string &f)
{
    m_recent_files.erase(std::remove(m_recent_files.begin(), m_recent_files.end(), f), m_recent_files.end());
}

vector<string> BackgroundImageLoader::recent_files_short(int head_length, int tail_length) const
{
    auto           total_length = head_length + tail_length + 3;
    vector<string> short_names;
    short_names.reserve(m_recent_files.size());
    for (auto f = m_recent_files.rbegin(); f != m_recent_files.rend(); ++f)
        short_names.push_back(((int)f->length() < total_length)
                                  ? *f
                                  : f->substr(0, head_length) + "..." + f->substr(f->length() - tail_length));
    return short_names;
}

/// A miniz reader over an in-memory archive, closed when it goes out of scope.
class ZipReader
{
public:
    explicit ZipReader(string_view bytes)
    {
        memset(&m_zip, 0, sizeof(m_zip));
        m_open = mz_zip_reader_init_mem(&m_zip, bytes.data(), bytes.size(), 0);
    }
    ~ZipReader()
    {
        if (m_open)
            mz_zip_reader_end(&m_zip);
    }
    ZipReader(const ZipReader &)            = delete;
    ZipReader &operator=(const ZipReader &) = delete;

    explicit operator bool() const { return m_open; }

    int num_entries() { return (int)mz_zip_reader_get_num_files(&m_zip); }
    int locate(const string &entry_path) { return mz_zip_reader_locate_file(&m_zip, entry_path.c_str(), nullptr, 0); }

    /// Stat entry `index`, failing for a directory.
    bool stat(int index, mz_zip_archive_file_stat &st)
    {
        return mz_zip_reader_file_stat(&m_zip, index, &st) && !st.m_is_directory;
    }

    /// Read a stat'ed entry into `buffer`, failing for an implausible declared size or a failed decompression.
    bool extract(const mz_zip_archive_file_stat &st, std::vector<char> &buffer)
    {
        if (!zip_entry_size_is_plausible(st.m_uncomp_size, st.m_comp_size, st.m_filename))
            return false;

        buffer.resize(st.m_uncomp_size);
        if (!mz_zip_reader_extract_to_mem(&m_zip, st.m_file_index, buffer.data(), buffer.size(), 0))
        {
            spdlog::warn("Failed to extract '{}' from the zip archive", st.m_filename);
            return false;
        }
        return true;
    }

private:
    mz_zip_archive m_zip;
    bool           m_open = false;
};

vector<std::pair<string, string>> zip_root_entries_with_suffix(string_view zip_bytes, const string &suffix)
{
    vector<std::pair<string, string>> found;

    ZipReader zip{zip_bytes};
    if (!zip)
        return found;

    string            suffix_lower = to_lower(suffix);
    std::vector<char> buffer;
    for (int i = 0, num = zip.num_entries(); i < num; ++i)
    {
        mz_zip_archive_file_stat stat;
        if (!zip.stat(i, stat))
            continue;

        fs::path entry_path = fs::path(stat.m_filename);
        // "root-level" means no directory component in the stored path
        if (entry_path.has_parent_path())
            continue;
        string name = entry_path.filename().u8string();
        if (name.size() < suffix_lower.size() ||
            to_lower(name.substr(name.size() - suffix_lower.size())) != suffix_lower)
            continue;

        if (!zip.extract(stat, buffer))
            continue;

        found.emplace_back(name, string(buffer.begin(), buffer.end()));
    }

    return found;
}

std::optional<string> zip_extract_entry(string_view zip_bytes, const string &entry_path)
{
    ZipReader zip{zip_bytes};
    if (!zip)
        return std::nullopt;

    int                      index = zip.locate(entry_path);
    mz_zip_archive_file_stat stat;
    std::vector<char>        buffer;
    if (index < 0 || !zip.stat(index, stat) || !zip.extract(stat, buffer))
        return std::nullopt;

    return string(buffer.begin(), buffer.end());
}

void BackgroundImageLoader::background_load(const string filename, std::optional<string_view> buffer,
                                            bool should_select, ImagePtr to_replace, const ImageLoadOptions &opts)
{
    if (should_select)
        spdlog::debug("will select image '{}'", filename);

    auto load_one = [this](const fs::path &path, std::optional<string_view> buffer, bool add_to_recent,
                           bool should_select, ImagePtr to_replace, const ImageLoadOptions &opts)
    {
        try
        {
            pending_images.emplace_back(std::make_shared<PendingImages>(path.u8string(), buffer, path, opts,
                                                                        add_to_recent, should_select, to_replace));
        }
        catch (const std::exception &e)
        {
            spdlog::error("Could not load image \"{}\": {}.", path.u8string(), e.what());
            return;
        }
    };

    // helper to extract zip buffer and schedule each contained image via load_one
    auto extract_and_schedule = [&](string_view zip_buffer, const string &zip_name, bool select_first,
                                    ImagePtr to_replace, const string &entry_pattern = "")
    {
        ZipReader zip{zip_buffer};
        if (!zip)
        {
            spdlog::error("Failed to open zip archive '{}'", zip_name);
            return 0;
        }

        int num        = zip.num_entries();
        int num_images = 0;

        spdlog::debug("Zip '{}' contains {} files, loading...", zip_name, num);
        std::vector<char> buffer(1000000); // reuse a buffer to reduce memory reallocations
        Timer             timer;
        for (int i = 0; i < num; ++i)
        {
            mz_zip_archive_file_stat stat;
            if (!zip.stat(i, stat))
                continue;

            fs::path entry_path = fs::path(stat.m_filename);

            auto fn = entry_path.filename().u8string();
            // skip hidden files (starting with '.')
            if (!fn.empty() && fn.front() == '.')
                continue;

            // skip files we can't load based on the extension
            if (!Image::loadable(entry_path.extension().u8string()))
                continue;

            // If entry_pattern is set, skip entries that don't match
            if (!entry_pattern.empty() && entry_path.u8string() != entry_pattern)
                continue;

            if (!zip.extract(stat, buffer))
                continue;

            string_view data{buffer.data(), buffer.size()};
            // build a combined filename that prepends the zip path to the entry path
            string combined = zip_name + "/" + entry_path.u8string();
            // schedule async load; do not add each entry to recent files
            load_one(fs::u8path(combined), data, false, select_first && num_images == 0, to_replace, opts);
            ++num_images;

            // If entry_pattern is set, we only want one entry
            if (!entry_pattern.empty())
                break;
        }

        if (!num_images)
            spdlog::warn("No loadable images found in '{}'", zip_name);

        spdlog::info("Loading files in the zip archive took {:f} seconds.", timer.elapsed() / 1000.f);

        return num_images;
    };

    auto path = fs::u8path(filename);

    std::error_code path_ec;
    if (buffer)
    {
        // a buffer was supplied, so the bytes are there and `filename` is only a name
        spdlog::info("Loading image '{}' from {:.0h} buffer.", filename, human_readible{buffer->size()});

        if (to_lower(get_extension(filename)) == ".zip")
        {
            // a zip opened in its own right may be a session bundle
            if (hdrview()->try_load_zip_as_session(*buffer, filename))
                return;

            remove_recent_file(filename);
            if (extract_and_schedule(*buffer, filename, should_select, to_replace))
                add_recent_file(filename);
        }
        else
            load_one(path, buffer, false, should_select, to_replace, opts);
        return;
    }
#if !defined(__EMSCRIPTEN__)
    else if (fs::is_directory(path, path_ec) && !path_ec)
    {
        spdlog::info("Loading images from folder '{}'", filename);

        std::error_code ec;
        auto            canon_p = fs::weakly_canonical(path, ec);
        if (ec)
        {
            spdlog::error("Could not access directory '{}': {}.", filename, ec.message());
            return;
        }
        m_directories.emplace(canon_p);

        vector<fs::directory_entry> entries;
        for (auto const &entry : fs::directory_iterator{canon_p, ec})
        {
            if (entry.is_directory())
                continue;

            if (Image::loadable(entry.path().extension().u8string()))
            {
                m_existing_files.emplace(entry);
                entries.emplace_back(entry);
            }
        }

        if (ec)
            spdlog::error("Could not list directory '{}': {}.", filename, ec.message());

        sort(begin(entries), end(entries),
             [](const auto &a, const auto &b) { return natural_less(a.path().string(), b.path().string()); });

        for (size_t i = 0; i < entries.size(); ++i)
        {
            // spdlog::info("Loading file '{}'...", entries[i].path().u8string());
            load_one(entries[i].path(), buffer, false, i == 0 ? should_select : false, to_replace, opts);
        }

        // only a folder that opened something belongs in the recent list
        if (entries.empty())
            spdlog::warn("No loadable images found in '{}'.", filename);
        else
            add_recent_file(filename); // this moves the folder to the top of the recent files list
    }
#endif
    else // a regular file
    {
        // remove any instances of filename from the recent files list until we know it has loaded successfully
        remove_recent_file(filename);
        string zip_fn, entry_fn;
        bool   is_zip_entry = split_zip_entry(filename, zip_fn, entry_fn);

        auto zip_path = fs::u8path(zip_fn);

        std::error_code zip_ec;
        bool zip_exists = fs::exists(zip_path, zip_ec) && !zip_ec && fs::is_regular_file(zip_path, zip_ec) && !zip_ec;
        if (!zip_exists)
        {
            spdlog::error("File '{}' does not exist or is not a regular file.", zip_path.u8string());
            return;
        }

        // If the file is a zip on disk, read into memory and extract
        if (is_zip_entry)
        {
            std::ifstream is(zip_path, std::ios::binary);
            if (!is)
            {
                spdlog::error("Failed to open zip file '{}'", zip_path.u8string());
                return;
            }

            spdlog::debug("Loading zip file into memory buffer...");
            Timer             timer;
            std::vector<char> buf((std::istreambuf_iterator<char>(is)), std::istreambuf_iterator<char>());
            if (buf.empty())
            {
                spdlog::warn("Zip file '{}' is empty", zip_path.u8string());
                return;
            }
            spdlog::info("Loading zip file data took {:f} seconds.", timer.elapsed() / 1000.f);

            // a non-empty entry_fn means "re-extract this one already-known entry", not "a zip was just
            // opened"; only the latter is a candidate session bundle
            if (entry_fn.empty() && hdrview()->try_load_zip_as_session(string_view(buf.data(), buf.size()), zip_fn))
                return;

            if (extract_and_schedule(string_view(buf.data(), buf.size()), zip_fn, should_select, to_replace, entry_fn))
                add_recent_file(filename);
        }
        else
        {
            // spdlog::info("Loading file '{}'...", filename);
            load_one(filename, buffer, true, should_select, to_replace, opts);
        }
    }
}

bool BackgroundImageLoader::add_watched_directory(const std::filesystem::path &dir, bool ignore_existing)
{
    if (dir.empty())
        return false;

    spdlog::trace("adding watched folder '{}'", dir.string());
    std::error_code ec;
    auto            canon_p = fs::weakly_canonical(dir, ec);
    if (ec)
    {
        spdlog::error("Could not access directory '{}': {}.", dir.u8string(), ec.message());
        return false;
    }
    m_directories.emplace(canon_p);
    m_explicit_directories.emplace(canon_p);

    if (!ignore_existing)
        return true;

    // if we are ignoring existing files, add all files in the directory to m_existing_files
    for (auto const &entry : fs::directory_iterator{canon_p, ec})
    {
        if (entry.is_directory() || !entry.is_regular_file())
            continue;

        if (Image::loadable(entry.path().extension().u8string()))
            m_existing_files.emplace(entry);
    }

    return true;
}

void BackgroundImageLoader::remove_watched_directories(std::function<bool(const fs::path &)> criterion,
                                                       bool                                  keep_explicit)
{
    // Remove directories that match the criterion
    for (auto it = m_directories.begin(); it != m_directories.end();)
    {
        if (criterion(*it) && !(keep_explicit && m_explicit_directories.count(*it)))
        {
            m_explicit_directories.erase(*it);
            it = m_directories.erase(it);
        }
        else
            ++it;
    }

    // Keep only files whose parent directory is still in m_directories
    for (auto it = m_existing_files.begin(); it != m_existing_files.end();)
    {
        if (std::any_of(m_directories.begin(), m_directories.end(),
                        [&file_path = *it](const fs::path &dir) { return file_path.parent_path() == dir; }))
            ++it;
        else
            it = m_existing_files.erase(it);
    }
}

void BackgroundImageLoader::get_loaded_images(function<void(ImagePtr, ImagePtr, bool)> callback)
{
    // take the finished loads out of the pending list before running any callbacks, since a callback may
    // schedule further loads, and pending_images must not be iterated while that happens
    vector<shared_ptr<PendingImages>> finished;
    for (auto it = pending_images.begin(); it != pending_images.end();)
    {
        if ((*it)->computation.ready())
        {
            finished.push_back(std::move(*it));
            it = pending_images.erase(it);
        }
        else
            ++it;
    }

    for (auto &p : finished)
    {
        // finalize the computation
        try
        {
            p->computation.wait();
        }
        catch (const std::exception &e)
        {
            spdlog::error("Could not load image \"{}\": {}.", p->filename, e.what());
            continue;
        }

        if (p->images.empty())
            continue;

        // only the first image replaces to_replace and gets selected; the rest are plain additions
        for (size_t i = 0; i < p->images.size(); ++i)
            callback(p->images[i], i == 0 ? p->to_replace : ImagePtr{}, p->should_select && i == 0);

        // if loading was successful, add the filename to the recent list
        if (p->add_to_recent)
            add_recent_file(p->filename);

        // a later in-flight reload of the same image should replace the image that just replaced it,
        // not arrive as a duplicate
        if (p->to_replace)
        {
            auto replacement = p->images.front();
            auto retarget    = [&](vector<shared_ptr<PendingImages>> &v)
            {
                for (auto &q : v)
                    if (q && q != p && q->to_replace == p->to_replace)
                        q->to_replace = replacement;
            };
            retarget(finished);
            retarget(pending_images);
        }
    }
}

void BackgroundImageLoader::load_new_and_modified_files()
{
    // reload any modified files
    for (int i = 0; i < hdrview()->num_images(); ++i)
    {
        auto img = hdrview()->image(i);

        if (img->is_live)
            continue; // its pixels are pushed in by another process; no file to watch

        std::error_code ec;
        if (!fs::exists(img->path, ec) || ec)
        {
            // this loop revisits every loaded image on each poll, so m_missing_files_warned limits the warning
            // to once per disappearance
            if (m_missing_files_warned.insert(img->path).second)
                spdlog::warn("File[{}] '{}' no longer exists, skipping reload.", i, img->path.u8string());
            if (auto it = m_existing_files.find(img->path); it != m_existing_files.end())
                m_existing_files.erase(it);
            continue;
        }
        m_missing_files_warned.erase(img->path);

        fs::file_time_type last_modified;
        try
        {
            last_modified = fs::last_write_time(img->path);
        }
        catch (...)
        {
            continue;
        }

        if (last_modified != img->last_modified)
        {
            // Updating the last-modified date prevents double-scheduled reloads if the load take a lot of time or
            // fails.
            img->last_modified = last_modified;
            hdrview()->reload_image(img);
        }
    }

    // load new files
    std::error_code ec;
    for (const auto &dir : m_directories)
        for (auto const &entry : fs::directory_iterator{dir, ec})
        {
            if (entry.is_directory())
                continue;

            const auto p = entry.path();
            if (m_existing_files.count(p))
                continue;

            if (Image::loadable(p.extension().u8string()))
            {
                m_existing_files.emplace(p);
                background_load(p.u8string());
            }
        }
}

void BackgroundImageLoader::draw_gui()
{
    ImGui::IconButton(hdrview()->action("Watch for changes"), true);
    ImGui::SameLine();
    ImGui::IconButton(hdrview()->action("Add watched folder..."), true);

    // The renderer section above can leave no room in a short panel. We keep the header and one row visible, and let
    // the panel scroll.
    const float row    = ImGui::GetTextLineHeight() + 2.f * ImGui::GetStyle().CellPadding.y;
    const float height = std::max(ImGui::GetContentRegionAvail().y, 2.f * row);
    if (ImGui::BeginTable("Watched folders", 1, ImGui::ListTableFlags, ImVec2(0.f, height)))
    {
        const float icon_width = ImGui::IconSize().x;
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, ImGui::GetStyle().FramePadding.y));
        ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, icon_width);

        ImGui::TableSetupScrollFreeze(0, 1); // Make row always visible
        ImGui::TableSetupColumn("Watched folders", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();

        fs::path to_remove;
        for (const auto &path : m_directories)
        {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::SmallButton(fmt::format("{}##{}", ICON_MY_CLOSE_SMALL, path.string()).c_str()))
                to_remove = path;

            ImGui::SameLine();

            ImGui::BeginDisabled(!(*hdrview()->action("Watch for changes").p_selected));
            string text = ImGui::TruncatedText(path.string(), ICON_MY_ADD_WATCHED_FOLDER);
            ImGui::TextUnformatted(ICON_MY_ADD_WATCHED_FOLDER);
            ImGui::SameLine(0.f, 0.f);
            ImGui::TextAligned2(1.0f, -FLT_MIN, text.c_str());
            ImGui::EndDisabled();
        }

        if (!to_remove.empty())
            remove_watched_directories([to_remove](const fs::path &path) { return path == to_remove; });
        ImGui::PopStyleVar(2);
        ImGui::EndTable();
    }
}

// at four float channels, the pixel cap alone is already 4 GB
static constexpr int64_t k_max_image_dimension = 65536;
static constexpr int64_t k_max_image_pixels    = 1ll << 28;

void check_image_dimensions(int64_t width, int64_t height, string_view format)
{
    if (width <= 0 || height <= 0)
        throw std::invalid_argument{fmt::format("{}: image has no pixels ({}x{}).", format, width, height)};

    if (width > k_max_image_dimension || height > k_max_image_dimension || width * height > k_max_image_pixels)
        throw std::invalid_argument{
            fmt::format("{}: image dimensions {}x{} are implausibly large.", format, width, height)};
}

// DEFLATE cannot expand data by more than 1032:1, so a larger ratio is a claim the archive's own bytes
// cannot back; stored entries have a ratio of 1
static constexpr uint64_t k_max_zip_expansion_ratio = 1032;
// a bound the ratio test cannot catch: an archive can honestly hold gigabytes of compressible data, and the
// entry is read whole into memory before we can tell whether it is an image
static constexpr uint64_t k_max_zip_entry_bytes = 2ull << 30;

bool zip_entry_size_is_plausible(uint64_t uncompressed_size, uint64_t compressed_size, string_view entry_name)
{
    if (uncompressed_size > k_max_zip_entry_bytes)
    {
        spdlog::warn("Skipping zip entry '{}': it declares {:.0h}, more than any image HDRView can load.", entry_name,
                     human_readible{(size_t)uncompressed_size});
        return false;
    }

    // an empty entry still compresses to a non-empty stream, so clamp the divisor to 1
    if (uncompressed_size > k_max_zip_expansion_ratio * std::max<uint64_t>(compressed_size, 1))
    {
        spdlog::warn("Skipping zip entry '{}': it declares {:.0h} stored in {:.0h}, which no deflate stream "
                     "could expand to.",
                     entry_name, human_readible{(size_t)uncompressed_size}, human_readible{(size_t)compressed_size});
        return false;
    }

    return true;
}

const ImageLoadOptions &load_image_options() { return s_opts; }

void draw_load_image_options_dialog(bool &open)
{
    if (ImGui::BeginModalDialog("Image loading options...", open, ImGui::DialogPosition::Center))
    {
        ImGui::PushTextWrapPos(350.0f);
        ImGui::Text("These options control how images are loaded. They will be applied to all images opened "
                    "from now on, including those opened via the main \"Open image\" dialog.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        static char buf[256] = "";
        if (s_opts.channel_selector != buf)
            snprintf(buf, sizeof(buf), "%s", s_opts.channel_selector.c_str());
        if (ImGui::InputTextWithHint("Channel selector", ICON_MY_FILTER " Filter 'include,-exclude'", buf,
                                     IM_ARRAYSIZE(buf)))
            s_opts.channel_selector = string(buf);
        ImGui::Tooltip("If the image file contains multiple images or channels (e.g. multi-part EXR files), you can "
                       "specify which part(s) to load here. This is a comma-separated list of part,layer, or channel "
                       "names to include or (prefixed with '-') exclude.\n\n For example, \"diffuse,specular\" will "
                       "only load layers which contain either of these two words, and \"-.A\" would exclude channels "
                       "named \"A\". Leave empty to load all parts.");

        ImGui::CompactCheckbox("Override file's transparency type", &s_opts.override_transparency);
        ImGui::Tooltip("By default HDRView follows what the file says about its alpha channel. Enable this to state "
                       "the interpretation yourself, for a file whose semi-transparent areas read too dark or too "
                       "bright, or whose fourth channel is really a mask rather than transparency.");

        if (s_opts.override_transparency)
        {
            ImGui::Indent();
            ImGui::PushItemWidth(ImGui::CalcItemWidth() - ImGui::GetStyle().IndentSpacing);
            if (ImGui::BeginCombo("Transparency", transparency_override_name(s_opts.transparency_override)))
            {
                for (TransparencyType a = 0; a < TransparencyType_COUNT; ++a)
                {
                    const bool is_selected = s_opts.transparency_override == a;
                    if (ImGui::Selectable(transparency_override_name(a), is_selected))
                        s_opts.transparency_override = a;

                    if (is_selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            ImGui::Tooltip("\"None\" loads a fourth channel as ordinary data rather than transparency: it is grouped "
                           "on its own and nothing is multiplied by it.\n\nThe two premultiplied kinds differ in "
                           "where the multiply happened. Nearly every application multiplies the encoded values, "
                           "which is \"after transfer\"; \"in linear light\" is the other order, and the two coincide "
                           "for formats whose samples are already linear.");
            ImGui::PopItemWidth();
            ImGui::Unindent();
        }

        ImGui::CompactCheckbox("Override file's color profile", &s_opts.override_profile);
        ImGui::Tooltip("By default, HDRView tries to detect the color profile of the image from metadata stored in the "
                       "file. Enabling this option instructs HDRView to ignore any color profile information in the "
                       "file and instead use the settings you select below.");

        if (s_opts.override_profile)
        {
            ImGui::Indent();
            // item width comes from the window, not the current indent, so narrow by the indent to keep the
            // labels (drawn just past each widget) aligned with the non-indented widgets above
            ImGui::PushItemWidth(ImGui::CalcItemWidth() - ImGui::GetStyle().IndentSpacing);
            // ImGui::BeginDisabled(!s_opts.override_profile);

            if (ImGui::BeginCombo("Color gamut", color_gamut_name(s_opts.gamut_override),
                                  ImGuiComboFlags_HeightLargest))
            {
                auto csn = color_gamut_names();
                for (ColorGamut n = ColorGamut_FirstNamed; n <= ColorGamut_LastNamed; ++n)
                {
                    auto       cg          = (ColorGamut_)n;
                    const bool is_selected = (s_opts.gamut_override == n);
                    if (ImGui::Selectable(csn[n], is_selected))
                        s_opts.gamut_override = cg;

                    // Set the initial focus when opening the combo (scrolling + keyboard
                    // navigation focus)
                    if (is_selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            if (ImGui::BeginCombo("Transfer function", transfer_function_name(s_opts.tf_override).c_str()))
            {
                for (TransferFunction::Type i = TransferFunction::Linear; i < TransferFunction::Count; ++i)
                {
                    auto       t           = (TransferFunction::Type_)i;
                    const bool is_selected = (s_opts.tf_override.type == t);
                    if (ImGui::Selectable(transfer_function_name({t, s_opts.tf_override.gamma}).c_str(), is_selected))
                        s_opts.tf_override.type = t;
                    if (is_selected)
                        ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }

            ImGui::BeginDisabled(s_opts.tf_override.type != TransferFunction::Gamma);
            if (s_opts.tf_override.type == TransferFunction::Gamma)
                ImGui::SliderFloat("Gamma", &s_opts.tf_override.gamma, 0.1f, 5.f);
            ImGui::EndDisabled();

            // ImGui::EndDisabled();
            ImGui::PopItemWidth();
            ImGui::Unindent();
        }

        ImGui::CompactCheckbox("Keep file's primaries and only linearize on load", &s_opts.keep_primaries);
        ImGui::Tooltip(
            "HDRView can either 1) convert all pixel values to the working linear Rec709/sRGB color space upon "
            "loading, or 2) only linearize the pixel values on load while retaining the file's original color "
            "gamut/primaries.\n\n With option 2, HDRView will still try to deduce the file's primaries during load, "
            "but it keeps the color values in the file's color space, only transforming colors to HDRView's working "
            "color space during display. This can be useful if you want to inspect the (linearized) pixel values in "
            "the image's native color space. It is exact when the file unambiguously defines the color primaries via "
            "CICP, but color shifts may occur if the color space is specified using a general ICC profile.");

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        {
            // the checkbox and the slider are two views of one number: a ceiling in stops, infinity for none
            bool full = !std::isfinite(s_opts.gainmap_headroom);
            if (ImGui::CompactCheckbox("Reconstruct HDR gain maps fully", &full))
                s_opts.gainmap_headroom = full ? k_full_gainmap_headroom : 2.f;
            ImGui::Tooltip("Some HDR photos -- from iPhones, and from recent Android phones -- store an SDR image "
                           "plus a gain map saying how much brighter the HDR rendition is. HDRView's working space "
                           "is unbounded, so by default it reconstructs the whole HDR rendition.\n\nTurn this off to "
                           "cap how far the reconstruction goes, or to see the SDR image the file actually stores.");

            if (!full)
            {
                ImGui::Indent();
                ImGui::PushItemWidth(ImGui::CalcItemWidth() - ImGui::GetStyle().IndentSpacing);

                ImGui::SliderFloat("Gain map headroom", &s_opts.gainmap_headroom, 0.f, 10.f, "%.2f stops");
                ImGui::Tooltip("Stops of brightening to reconstruct, at most. A file whose gain map asks for less "
                               "than this is unaffected; zero shows the SDR image as stored.");

                ImGui::PopItemWidth();
                ImGui::Unindent();
            }

            ImGui::CompactCheckbox("Keep the renditions a gain-mapped file stores", &s_opts.gainmap_renditions);
            ImGui::Tooltip("A gain-mapped file holds a base rendition plus a map, and the image above is the two "
                           "combined. With this on, both are kept as their own \"base\" and \"gainmap\" channel "
                           "groups, so everything in the file is loaded rather than only the result.\n\nCosts "
                           "roughly 75% more memory for a color image with a single-channel map.");
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        if (ImGui::BeginTable("FormatOrderTable", 3,
                              ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_Reorderable |
                                  ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable |
                                  ImGuiTableFlags_SortTristate))
        {
            ImGui::TableSetupScrollFreeze(0, 1); // Freeze the header row
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoSort, 0.0f, 0);
            ImGui::TableSetupColumn(" ", ImGuiTableColumnFlags_None, 0.0f, 1); // Only this column is sortable
            ImGui::TableSetupColumn("Image loading format order (drag to reorder):", ImGuiTableColumnFlags_NoSort, 0.0f,
                                    2);
            ImGui::TableHeadersRow();

            // Handle sorting
            if (ImGuiTableSortSpecs *sort_specs = ImGui::TableGetSortSpecs())
            {
                if (sort_specs->SpecsDirty && sort_specs->SpecsCount > 0)
                {
                    const ImGuiTableColumnSortSpecs &spec = sort_specs->Specs[0];
                    if (spec.ColumnIndex == 1) // Only sort if the "Enabled" column is selected
                    {
                        std::stable_sort(g_loaders.begin(), g_loaders.end(),
                                         [spec](const LoaderEntry &a, const LoaderEntry &b)
                                         {
                                             if (spec.SortDirection == ImGuiSortDirection_Ascending)
                                                 return a.enabled < b.enabled;
                                             else if (spec.SortDirection == ImGuiSortDirection_Descending)
                                                 return a.enabled > b.enabled;
                                             else
                                                 return false;
                                         });
                    }
                    sort_specs->SpecsDirty = false;
                }
            }

            int drag_src = -1, drag_dst = -1;
            for (int n = 0; n < (int)g_loaders.size(); n++)
            {
                ImGui::TableNextRow();

                // Order number column
                ImGui::TableSetColumnIndex(0);
                ImGui::Text("%d", n + 1);

                // Enabled checkbox column
                ImGui::TableSetColumnIndex(1);
                ImGui::PushID(n);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, 0.0f));
                ImGui::CompactCheckbox("##enabled", &g_loaders[n].enabled);
                ImGui::PopStyleVar();
                ImGui::PopID();

                // Format name column
                ImGui::TableSetColumnIndex(2);
                if (!g_loaders[n].enabled)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

                // Remove highlight for Selectable
                ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));        // No highlight when selected
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0)); // No highlight on hover

                if (ImGui::Selectable(g_loaders[n].name.c_str(), false,
                                      ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_NoAutoClosePopups))
                {
                }
                ImGui::PopStyleColor(2);
                if (!g_loaders[n].enabled)
                    ImGui::PopStyleColor();

                // allow reordering by dragging. just record the source and destination indices
                if (ImGui::IsItemActive() && !ImGui::IsItemHovered())
                {
                    drag_src = n;
                    drag_dst = n + (ImGui::GetMouseDragDelta(0).y < 0.f ? -1 : 1);
                }
            }

            // now that we are outside the loop, perform the reordering if needed
            if (drag_src >= 0 && drag_dst >= 0 && drag_dst < (int)g_loaders.size() && drag_src != drag_dst)
            {
                std::swap(g_loaders[drag_src], g_loaders[drag_dst]);
                ImGui::ResetMouseDragDelta();
            }

            ImGui::EndTable();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        auto result = ImGui::DialogButtons("OK", "Reset options to defaults");
        if (result == ImGui::DialogResult::Confirm)
            ImGui::CloseCurrentPopup();
        else if (result == ImGui::DialogResult::Cancel)
        {
            s_opts    = ImageLoadOptions{};
            g_loaders = default_loaders();
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndPopup();
    }
}

vector<ImagePtr> load_image(istream &is, string_view filename, const ImageLoadOptions &opts)
{
    Timer     timer;
    ScopedMDC mdc{"file", string(get_filename(filename))};
    try
    {
        if (!is.good())
            throw invalid_argument("Invalid input stream");

        vector<ImagePtr> images;
        string           active_loader = "";
        for (auto &loader : g_loaders)
        {
            if (!loader.enabled)
                continue;
            is.clear();
            is.seekg(0, std::ios::beg);
            spdlog::debug("Trying {} loader...", loader.name);
            if (loader.try_load(is, filename, opts, images) && !images.empty())
            {
                active_loader = loader.name;
                break;
            }
        }
        if (active_loader.empty())
            throw invalid_argument("This doesn't seem to be a supported image file.");

        // compute size of the input stream
        is.clear();
        std::streampos pos = is.tellg();
        is.seekg(0, std::ios::end);
        std::streampos size = is.tellg();
        is.seekg(pos);

        // EXR and JPEG XL apply the channel selector while decoding; every other loader ignores it, so we
        // apply it here to whatever they produced
        ImGuiTextFilter filter{opts.channel_selector.c_str()};
        filter.Build();

        vector<ImagePtr> kept;
        kept.reserve(images.size());
        for (auto i : images)
        {
            try
            {
                if (!opts.channel_selector.empty())
                {
                    // we qualify each channel by its part and prefix a '.', so that a selector like "-.A" excludes
                    // a bare "A" as well as a layer's "diffuse.A"
                    auto excluded = [&](const Channel &c)
                    {
                        auto name = i->partname.empty() ? "." + c.name : fmt::format(".{}.{}", i->partname, c.name);
                        return !filter.PassFilter(name.c_str());
                    };
                    i->channels.erase(remove_if(begin(i->channels), end(i->channels), excluded), end(i->channels));

                    if (i->channels.empty())
                    {
                        spdlog::debug("Skipping part '{}': no channels match the selector '{}'", i->partname,
                                      opts.channel_selector);
                        continue;
                    }
                }

                i->filename   = filename;
                i->size_bytes = static_cast<size_t>(size);
                // the loaders have already applied the override to transparency; we record the option itself so
                // that a reload or a saved session can repeat it
                if (opts.override_transparency)
                    i->transparency_override = opts.transparency_override;
                // If multiple image "parts" were loaded and they have names, store these names in the image's
                // channel selector. This is useful if we later want to reload a specific image part from the
                // original file.
                if (i->partname.empty())
                    i->channel_selector = opts.channel_selector;
                else
                {
                    const auto selector_parts = split(opts.channel_selector, ",");
                    if (opts.channel_selector.empty())
                        i->channel_selector = i->partname;
                    else if (find(begin(selector_parts), end(selector_parts), i->partname) == end(selector_parts))
                        i->channel_selector = fmt::format("{},{}", i->partname, opts.channel_selector);
                    else
                        i->channel_selector = opts.channel_selector;
                }
                i->short_name = i->file_and_partname();

                i->finalize();
                kept.push_back(i);
            }
            catch (const exception &e)
            {
                spdlog::error("Skipping image loaded from \"{}\" due to error:\n\t{}", filename, e.what());
                continue; // skip this image
            }
        }
        spdlog::info("Loaded {} images from {} using {} in {:f} seconds.", kept.size(), filename, active_loader,
                     timer.elapsed() / 1000.f);
        return kept;
    }
    catch (const exception &e)
    {
        spdlog::error("Unable to load image file \"{}\":\n\t{}", filename, e.what());
    }
    return {};
}