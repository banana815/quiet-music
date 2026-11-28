#include "catalog_api.h"
#include <iostream>
#include <limits>
#include <map>

// Only synthetic documents. This executable never starts Backend/the core and
// never reads credentials, touches the network or opens windows.
using catalog_api::json;
namespace {
int checks = 0;
void Check(bool value, const char* description) {
    ++checks;
    if(!value) throw std::runtime_error(description);
}
template<class F> void Reject(F action, const char* description) {
    ++checks;
    try { action(); }
    catch(const std::runtime_error& error) {
        // Errors must not repeat remote payloads or token-like content.
        if(std::string(error.what()).find("fixture-secret") != std::string::npos)
            throw std::runtime_error("remote content escaped into an error");
        return;
    }
    throw std::runtime_error(description);
}
json Song(const std::string& id) {
    return {{"type","songs"},{"id",id},{"attributes",{
        {"name","Fixture song"},{"artistName","Fixture artist"},{"albumName","Fixture album"},
        {"durationInMillis",123456},{"playParams",{{"id",id},{"kind","song"}}}}}};
}
json Tracks(size_t count) {
    auto data = json::array();
    for(size_t i = 0; i < count; ++i) data.push_back(Song(std::to_string(i + 1)));
    return data;
}
void Paths() {
    const std::string route = "/v1/catalog/us/search";
    const auto good = route + "?term=%E9%9F%B3%E4%B9%90&types=songs&offset=25";
    Check(catalog_api::ValidateNext(good, route) == good, "encoded search query must remain opaque");
    Check(catalog_api::ValidateNext("", route).empty(), "empty next must finish paging");
    for(const auto* path : {
        "https://fixture-secret.invalid/v1/catalog/us/search", "//fixture-secret.invalid/v1/catalog/us/search",
        "/v1/catalog/us/search\r\nAuthorization:fixture-secret", "/v1/catalog/us/search#fragment",
        "/v1/catalog/us/../me/search", "/v1/catalog/us/./search", "/v1/catalog/us/%2e%2e/search",
        "/v1/catalog/us/search/..", "/v1/catalog/us/search\\next", "/v1/catalog/us//search",
        "/v1/catalog/us/search?term=%", "/v1/catalog/us/search?term=%XY", "/v1/evil/search"}) {
        Reject([&]{catalog_api::ValidateApiPath(path);}, "unsafe path accepted");
    }
    Reject([&]{catalog_api::ValidateNext("/v1/me/library/playlists", route);}, "next changed the resource route");
    Reject([&]{catalog_api::ValidateNext("/v1/catalog/gb/search?offset=25", route);}, "next changed the storefront");
    Reject([&]{catalog_api::ValidateApiPath(route + "?term=" + std::string(8192, 'x'));}, "oversized path accepted");
    Check(catalog_api::TrackPath("album", "123", "us") == "/v1/catalog/us/albums/123/tracks?limit=100", "album endpoint");
    Check(catalog_api::TrackPath("playlist", "pl.fixture", "cn") == "/v1/catalog/cn/playlists/pl.fixture/tracks?limit=100", "catalog playlist endpoint");
    Check(catalog_api::TrackPath("library-playlist", "p.fixture", "") == "/v1/me/library/playlists/p.fixture/tracks?limit=100&include=catalog", "library playlist endpoint");
    Reject([]{catalog_api::TrackPath("album","../fixture-secret","us");}, "path injection in collection ID");
    Reject([]{catalog_api::TrackPath("album","pl.invalid","us");}, "nonnumeric album ID");
    Reject([]{catalog_api::TrackPath("movie","123","us");}, "unsupported collection type");
    Reject([]{catalog_api::TrackPath("album","123","US");}, "invalid storefront");
}
void Mapping() {
    const auto catalog = catalog_api::Song(Song("123"));
    Check(catalog["id"] == "123" && catalog["kind"] == "song" && catalog["playable"] == true, "catalog song mapping");
    Check(catalog["durationMs"] == 123456 && catalog["album"] == "Fixture album", "song metadata");
    auto unavailable = Song("123");
    unavailable["attributes"].erase("playParams");
    unavailable["attributes"]["previews"] = json::array({{{"url","https://fixture-secret.invalid/preview"}}});
    Check(catalog_api::Song(unavailable)["playable"] == false, "preview must not become playable audio");
    auto library = Song("i.fixture");
    library["type"] = "library-songs";
    library["attributes"]["playParams"] = {{"id","i.fixture"},{"kind","song"},{"isLibrary",true},{"catalogId","456"}};
    auto mapped = catalog_api::Song(library);
    Check(mapped["id"] == "456" && mapped["sourceId"] == "i.fixture" && mapped["playable"] == true, "library catalogId mapping");
    library["attributes"]["playParams"].erase("catalogId");
    library["relationships"] = {{"catalog",{{"data",json::array({{{"id","789"},{"type","songs"}}})}}}};
    Check(catalog_api::Song(library)["id"] == "789", "library catalog relationship mapping");
    library.erase("relationships");
    mapped = catalog_api::Song(library);
    Check(mapped["id"] == "" && mapped["playable"] == false && !mapped["unavailableReason"].get<std::string>().empty(), "unmatched library ID must remain unplayable with reason");
    library["attributes"]["playParams"]["catalogId"] = "fixture-secret.invalid";
    Check(catalog_api::Song(library)["playable"] == false, "catalog playback IDs must be numeric");
    auto video = Song("123"); video["type"] = "music-videos";
    Check(catalog_api::Song(video)["playable"] == false, "music video must not enter audio queue");
    for(const auto& hostile : {json(), json::array(), json(true), json("fixture-secret"), json(123)}) {
        Check(catalog_api::Song(hostile)["playable"] == false, "unexpected row type must not throw JSON type errors");
        auto row = Song("123"); row["attributes"] = hostile;
        Check(catalog_api::Song(row)["playable"] == false, "unexpected attribute type must remain unplayable");
        row = Song("123"); row["attributes"]["playParams"] = hostile;
        Check(catalog_api::Song(row)["playable"] == false, "unexpected playParams type must remain unplayable");
    }
    for(const auto& duration : {json(-1), json(1.5), json("123"), json(std::numeric_limits<unsigned long long>::max())}) {
        auto row = Song("123"); row["attributes"]["durationInMillis"] = duration;
        Check(catalog_api::Song(row)["durationMs"] == 0, "invalid duration must not overflow or throw");
    }
}
void Pages() {
    const std::string route = "/v1/catalog/us/search";
    for(const auto& type : {std::string("albums"), std::string("playlists")}) {
        const auto kind = type == "albums" ? "album" : "playlist";
        json resource = {{"id",type == "albums" ? "123" : "pl.fixture"},{"type",type},{"attributes",{{"name","Fixture"},{"artistName","Artist"},{"curatorName","Curator"}}}};
        json document = {{"results",{{type,{{"data",json::array({resource})},{"next",route + "?offset=25&types=" + type}}}}}};
        const auto page = catalog_api::Page(document,type,route,true);
        Check(page["items"][0]["kind"] == kind && page["items"].size() == 1, "collection search page mapping");
        Check(!page["next"].get<std::string>().empty(), "collection search pagination preserved");
    }
    json library = {{"data",json::array({{{"id","p.fixture"},{"type","library-playlists"},{"attributes",{{"name","My playlist"}}}}})}};
    Check(catalog_api::Page(library,"library-playlists","/v1/me/library/playlists",false)["items"][0]["kind"] == "library-playlist", "library playlist page");
    Check(catalog_api::Page({{"results",json::object()}},"songs",route,true)["items"].empty(), "omitted empty search category");
    auto songs = json{{"results",{{"songs",{{"data",json::array({Song("123")})}}}}}};
    Check(catalog_api::Page(songs,"songs",route,true)["items"][0]["id"] == "123", "song search page");
    for(const auto& bad : {json(), json::array(), json{{"results",json::array()}}, json{{"results",{{"songs",{{"data","fixture-secret"}}}}}}})
        Reject([&]{catalog_api::Page(bad,"songs",route,true);}, "malformed page accepted");
    songs["results"]["songs"]["next"] = 123;
    Reject([&]{catalog_api::Page(songs,"songs",route,true);}, "wrong next type accepted");
    songs["results"]["songs"]["next"] = "https://fixture-secret.invalid/";
    Reject([&]{catalog_api::Page(songs,"songs",route,true);}, "foreign next accepted");
    library["data"][0]["id"] = "p.fixture/../../fixture-secret";
    Reject([&]{catalog_api::Page(library,"library-playlists","/v1/me/library/playlists",false);}, "unsafe collection identifier accepted");
    Reject([]{catalog_api::Parse("{ fixture-secret");}, "invalid JSON accepted");
    Reject([]{catalog_api::Parse("[]");}, "array API envelope accepted");
}
void Paging() {
    const auto initial = catalog_api::TrackPath("playlist","pl.fixture","us");
    const auto next = catalog_api::Route(initial) + "?offset=100&limit=100";
    std::map<std::string,json> pages = {{initial,{{"data",Tracks(100)},{"next",next}}},{next,{{"data",Tracks(27)}}}};
    size_t requests = 0;
    auto fetch = [&](const std::string& path) { ++requests; return pages.at(path); };
    const auto tracks = catalog_api::AllTracks(initial,fetch);
    Check(tracks.size() == 127 && requests == 2, "collection must fetch all pages beyond 25 and 100 tracks");
    Check(tracks[99]["id"] == "100" && tracks[100]["id"] == "1", "track order and intentional duplicates must be preserved");
    pages[initial]["next"] = "/v1/me/library/playlists"; requests = 0;
    Reject([&]{catalog_api::AllTracks(initial,fetch);}, "cross-resource next accepted");
    Check(requests == 1, "invalid next must be rejected before second request");
    pages[initial]["next"] = initial; requests = 0;
    Reject([&]{catalog_api::AllTracks(initial,fetch);}, "paging cycle accepted");
    Check(requests == 1, "cycle must not issue duplicate request");
    pages[initial] = {{"data",Tracks(5000)}};
    Check(catalog_api::AllTracks(initial,fetch).size() == 5000, "exact limit must be complete");
    pages[initial]["next"] = next;
    Reject([&]{catalog_api::AllTracks(initial,fetch);}, "limit plus next silently truncated");
    pages[initial] = {{"data",Tracks(5001)}};
    Reject([&]{catalog_api::AllTracks(initial,fetch);}, "oversized collection silently truncated");
    pages[initial] = {{"data",json::array({"fixture-secret"})}};
    Reject([&]{catalog_api::AllTracks(initial,fetch);}, "nonobject track row accepted");
    pages[initial] = {{"data",json::array()}};
    Check(catalog_api::AllTracks(initial,fetch).empty(), "empty playlist must be valid");
}
}
int main() {
    try { Paths(); Mapping(); Pages(); Paging(); }
    catch(const std::exception& error) { std::cerr << "Catalog fixture check failed: " << error.what() << '\n'; return 1; }
    std::cout << "Catalog fixture checks passed: " << checks << '\n';
    return 0;
}
