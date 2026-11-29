#include "asset/gltf.h"
#include "asset/path.h"
#include "asset/registry.h"

#include <glm/glm.hpp>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

int failures = 0;

void check(bool condition, const char* message)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

constexpr std::size_t kMiB = 1024u * 1024u;

using mr::asset::AssetKey;
using mr::asset::AssetRegistry;
using mr::asset::LoadOptions;
using mr::asset::Scene;

void testNormalizePath()
{
    check(mr::asset::normalizePath("a\\b\\c.txt") == "a/b/c.txt",
        "backslashes become forward slashes");
    check(mr::asset::normalizePath("/x/./y/../z.txt") == "/x/z.txt",
        "dot and dot-dot segments collapse");
    check(mr::asset::normalizePath("C:\\dir\\sub\\..\\f.glb") == "C:/dir/f.glb",
        "a drive-letter path keeps its root while collapsing");
    check(mr::asset::normalizePath("E:/code/Hub//Mr/a.glb") == "E:/code/Hub/Mr/a.glb",
        "repeated separators collapse");
    check(mr::asset::normalizePath("") == ".",
        "an empty path becomes the current directory");
    check(mr::asset::normalizePath(".") == ".",
        "a lone dot stays relative");
    check(mr::asset::normalizePath("../foo/x.glb") == "../foo/x.glb",
        "a leading dot-dot survives in a relative path");
    check(mr::asset::normalizePath("/../foo.glb") == "/foo.glb",
        "escaping past an absolute root clamps at the root");
    // The importer only ever sees the collapsed form, which is what lets a UNC
    // style path be compared but not preserved as a double root.
    check(mr::asset::normalizePath("//server/share/x.glb") == "/server/share/x.glb",
        "a UNC-style path collapses to one root");

    check(mr::asset::isAbsolutePath("C:/a.glb"), "a drive-letter path is absolute");
    check(mr::asset::isAbsolutePath("/a.glb"), "a leading slash is absolute");
    check(!mr::asset::isAbsolutePath("a/b.glb"), "a bare relative path is not absolute");
    check(!mr::asset::isAbsolutePath(""), "an empty path is not absolute");

    check(mr::asset::directoryOf("E:/code/a/b.glb") == "E:/code/a",
        "directoryOf drops the file name");
    check(mr::asset::directoryOf("E:/b.glb") == "E:/",
        "directoryOf keeps a drive root");
    check(mr::asset::directoryOf("/b.glb") == "/",
        "directoryOf of a rooted file is the root");
    check(mr::asset::directoryOf("b.glb") == ".",
        "directoryOf of a bare name is the current directory");

    check(mr::asset::asciiLower("AbC-1.glb") == "abc-1.glb",
        "asciiLower folds letters and leaves the rest");
}

void testUnderRoot()
{
    const std::string root = "E:/code/hub/mr/assets";
    check(mr::asset::isUnderRoot("E:/code/hub/mr/assets/tex/albedo.png", root),
        "a file below the root is inside it");
    check(mr::asset::isUnderRoot("E:/code/hub/mr/assets/./tex/../albedo.png", root),
        "an escaped-looking path is resolved before the comparison");
    check(!mr::asset::isUnderRoot("E:/code/hub/mr/assets/../outside.png", root),
        "a path that climbs out of the root is rejected");
    check(!mr::asset::isUnderRoot("E:/other/albedo.png", root),
        "a sibling directory is rejected");
    check(!mr::asset::isUnderRoot("E:/code/hub/mr/assets", root),
        "the root itself is not below the root");
#ifdef _WIN32
    check(mr::asset::isUnderRoot("e:/CODE/hub/MR/assets/albedo.png", root),
        "the containment test is case-insensitive on Windows");
    check(!mr::asset::isUnderRoot("E:/code/hub/mr/assetsx/albedo.png", root),
        "a prefix that is only a partial directory name is rejected");
#endif
}

void testAssetKey()
{
    const std::string fixture = std::string(MR_FIXTURE_DIR) + "/ktx2_uastc.gltf";
    const AssetKey defaultKey = mr::asset::makeAssetKey(fixture, -1, LoadOptions{});
    check(defaultKey.valid(), "an existing file produces a valid key");
    check(defaultKey.displayPath == fixture, "the key keeps the caller's spelling");
    // A real file has a size and a modification time, so the key cannot end in
    // the two zero fields a missing file leaves behind.
    check(defaultKey.id.size() > 4 && defaultKey.id.compare(defaultKey.id.size() - 4, 4, "|0|0") != 0,
        "the key carries non-zero stat fields for an existing file");

    const AssetKey otherScene = mr::asset::makeAssetKey(fixture, 0, LoadOptions{});
    check(!(defaultKey == otherScene), "a different scene index is a different key");

    const AssetKey noKtx2 = mr::asset::makeAssetKey(fixture, -1, LoadOptions{ false, true });
    check(!(defaultKey == noKtx2), "the KTX2 option bit changes the key");
    const AssetKey noDraco = mr::asset::makeAssetKey(fixture, -1, LoadOptions{ true, false });
    check(!(defaultKey == noDraco), "the Draco option bit changes the key");
    const AssetKey defaultVariant = mr::asset::makeAssetKey(
        fixture, -1, LoadOptions{ true, true, "Default" });
    check(!(defaultKey == defaultVariant), "a variant selection changes the key");
    check(defaultVariant == mr::asset::makeAssetKey(
                               fixture, -1, LoadOptions{ true, true, "Default" }),
        "the same variant selection folds to the same key");
    check(!(defaultVariant == mr::asset::makeAssetKey(
                                 fixture, -1, LoadOptions{ true, true, "Polished" })),
        "a different variant selection is a different key");
    check(defaultKey == mr::asset::makeAssetKey(fixture, -1, LoadOptions{}),
        "the same request folds to the same key");

#ifdef _WIN32
    std::string flipped = fixture;
    flipped[0] = static_cast<char>(flipped[0] - 'E' + 'e');
    check(flipped != fixture, "the case-flipped path is a different string");
    check(mr::asset::makeAssetKey(flipped, -1, LoadOptions{}) == defaultKey,
        "the same file opened with different case folds to one key");
#endif

    const std::string mixedSlashes = fixture;
    std::string backslashed = mixedSlashes;
    for (char& c : backslashed) {
        if (c == '/') {
            c = '\\';
        }
    }
    check(mr::asset::makeAssetKey(backslashed, -1, LoadOptions{}) == defaultKey,
        "backslash spelling folds to the same key");

    const AssetKey missing = mr::asset::makeAssetKey(
        std::string(MR_FIXTURE_DIR) + "/no_such_asset.glb", -1, LoadOptions{});
    check(missing.valid(), "a missing file still produces a key so the importer reports it");
    check(missing.id.compare(missing.id.size() - 4, 4, "|0|0") == 0,
        "a missing file leaves the stat fields zeroed");
    check(!(missing == defaultKey), "a missing file does not collide with an existing one");

    check(AssetKey{} != defaultKey, "an empty key is not equal to a real one");
    check(!AssetKey{}.valid(), "an empty key is not valid");
    check(mr::asset::AssetKeyHash{}(defaultKey) ==
            mr::asset::AssetKeyHash{}(mr::asset::makeAssetKey(fixture, -1, LoadOptions{})),
        "equal keys hash alike");
    check(defaultKey.label() == "ktx2_uastc.gltf", "the label is the file name alone");
    AssetKey embedded;
    embedded.displayPath = "E:/code/a/model.glb#image/3";
    check(embedded.label() == "model.glb#image/3",
        "an embedded view label keeps its index");
}

void testSceneRequestKey()
{
    const auto root = std::string(MR_FIXTURE_DIR);
    const std::string a = root + "/minimal_cube.glb";
    const std::string b = root + "/morph_sampling.glb";
    const LoadOptions options{};
    using mr::asset::makeSceneRequestKey;
    check(makeSceneRequestKey({{a, 1}}, options) == mr::asset::makeAssetKey(a, 1, options),
        "a one-source request keeps its original key");
    const auto mixed = makeSceneRequestKey({{a, 1}, {b, -1}}, options);
    check(mixed == makeSceneRequestKey({{a, 1}, {b, -1}}, options),
        "unchanged selections can use the same merged entry");
    check(mixed != makeSceneRequestKey({{a, 1}, {b, 0}}, options),
        "changing only the second source index changes the merged key");
    check(mixed != makeSceneRequestKey({{b, -1}, {a, 1}}, options),
        "source order is significant");
    check(makeSceneRequestKey({{a, 1}, {b, -1}, {b, -1}}, options) !=
        makeSceneRequestKey({{a, 1}, {b, -1}, {a, 1}}, options),
        "equal-length requests with different duplicate inputs stay distinct");
}

Scene makeSampleScene()
{
    Scene scene;
    scene.path = "E:/code/hub/mr/assets/sample.glb";
    scene.name = "sample";
    scene.boundsMin = glm::vec3(-1.0f, 0.0f, -2.0f);
    scene.boundsMax = glm::vec3(1.5f, 3.0f, 2.0f);

    scene.vertices.assign(3u, mr::asset::Vertex{});
    scene.vertices[0].position = glm::vec3(1.0f, 2.0f, 3.0f);
    scene.indices = { 0u, 1u, 2u };

    mr::asset::Primitive primitive;
    primitive.indexCount = 3u;
    primitive.vertexCount = 3u;
    primitive.material = 0u;
    primitive.skin = 0;
    primitive.jointBoundsMin = { glm::vec3(-1.0f), glm::vec3(-2.0f) };
    primitive.jointBoundsMax = { glm::vec3(1.0f), glm::vec3(2.0f) };
    primitive.lod = 0;
    scene.primitives.push_back(primitive);

    mr::asset::Material material;
    material.baseColorFactor = glm::vec4(0.2f, 0.4f, 0.6f, 1.0f);
    material.emissiveStrength = 3.0f;
    material.alphaMode = mr::asset::AlphaMode::Blend;
    material.doubleSided = true;
    material.baseColorTexture = mr::asset::TextureRef{ 0, 0, 0, {}, true };
    scene.materials.push_back(material);

    mr::asset::ImageData image;
    image.width = 4u;
    image.height = 4u;
    image.rgba.assign(4u * 4u * 4u, 0x7fu);
    image.format = mr::asset::ImageFormat::Rgba8;
    image.sourceKey = "E:/code/hub/mr/assets/sample_basecolor.png";
    scene.images.push_back(image);

    mr::asset::ImageData bc7;
    bc7.width = 64u;
    bc7.height = 64u;
    bc7.format = mr::asset::ImageFormat::Bc7;
    bc7.sourceKey = scene.path + "#image/1";
    bc7.mips.push_back(mr::asset::ImageMip{ 64u, 64u, std::vector<std::uint8_t>(16u * 16u * 16u, 1u) });
    bc7.mips.push_back(mr::asset::ImageMip{ 32u, 32u, std::vector<std::uint8_t>(8u * 8u * 16u, 2u) });
    scene.images.push_back(bc7);

    scene.samplers.push_back(mr::asset::SamplerDesc{});

    mr::asset::PunctualLight light;
    light.type = mr::asset::LightType::Spot;
    light.node = 0;
    scene.lights.push_back(light);

    mr::asset::SceneNode node;
    node.name = "root";
    node.inScene = true;
    node.worldTransform = glm::translate(glm::mat4(1.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    scene.nodes.push_back(node);
    scene.nodeOrder = { 0 };

    mr::asset::Skin skin;
    skin.joints = { 0 };
    skin.inverseBindMatrices = { glm::mat4(1.0f) };
    scene.skins.push_back(skin);

    mr::asset::MorphGeometry morph;
    morph.vertexBase = 0u;
    morph.vertexCount = 3u;
    morph.targetCount = 1u;
    morph.declaredTargetCount = 1u;
    morph.layout = mr::asset::MorphLayout::PositionNormal;
    morph.deltas.assign(6u, glm::vec4(0.5f));
    scene.morphs.push_back(morph);
    scene.nodeMorphWeights = { mr::asset::MorphWeightRange{ 0u, 1u } };
    scene.morphWeightDefaults = { 0.25f };

    mr::asset::Animation animation;
    animation.name = "clip";
    animation.duration = 2.0f;
    mr::asset::AnimationChannel channel;
    channel.node = 0;
    channel.path = mr::asset::AnimationPath::Translation;
    channel.sampler.times = { 0.0f, 1.0f, 2.0f };
    channel.sampler.values = { glm::vec4(0.0f), glm::vec4(1.0f), glm::vec4(2.0f) };
    animation.channels.push_back(channel);
    scene.animations.push_back(animation);

    mr::asset::LodChain chain;
    chain.root = 0;
    chain.levels = { { 0.5f, 1u, 1u }, { 0.0f, 1u, 1u } };
    scene.lodChains.push_back(chain);
    scene.dracoPrimitives = 2u;
    return scene;
}

void testSceneMetadata()
{
    const Scene source = makeSampleScene();
    const mr::asset::SceneMetadata metadata = mr::asset::makeSceneMetadata(source, 1.25);

    check(metadata.decodeMs == 1.25, "the snapshot records the decode time");
    const Scene& snapshot = metadata.scene;
    check(snapshot.vertices.empty() && snapshot.indices.empty(),
        "the snapshot drops the vertex and index arrays");
    check(snapshot.images[0].rgba.empty() && snapshot.images[1].mips.empty(),
        "the snapshot drops image pixels and mip chains");
    check(snapshot.morphs[0].deltas.empty(), "the snapshot drops morph deltas");

    check(source.vertices.size() == 3u && source.indices.size() == 3u &&
            source.images[0].rgba.size() == 64u && source.images[1].mips.size() == 2u &&
            source.morphs[0].deltas.size() == 6u,
        "the source scene keeps every bulk array");
    const std::size_t expectedReleased =
        3u * sizeof(mr::asset::Vertex) +
        3u * sizeof(std::uint32_t) +
        source.morphs[0].deltas.capacity() * sizeof(glm::vec4) +
        source.images[0].rgba.capacity() +
        source.images[1].mips.capacity() * sizeof(mr::asset::ImageMip) +
        source.images[1].mips[0].bytes.capacity() +
        source.images[1].mips[1].bytes.capacity();
    check(metadata.releasedBytes == expectedReleased,
        "the released total is exactly the geometry, pixels and deltas that went away");

    check(snapshot.path == source.path && snapshot.name == source.name,
        "the snapshot keeps the identity strings");
    check(snapshot.primitives.size() == source.primitives.size() &&
            snapshot.materials.size() == source.materials.size() &&
            snapshot.images.size() == source.images.size() &&
            snapshot.nodes.size() == source.nodes.size() &&
            snapshot.samplers.size() == source.samplers.size() &&
            snapshot.lights.size() == source.lights.size() &&
            snapshot.skins.size() == source.skins.size() &&
            snapshot.animations.size() == source.animations.size() &&
            snapshot.morphs.size() == source.morphs.size() &&
            snapshot.lodChains.size() == source.lodChains.size() &&
            snapshot.nodeOrder == source.nodeOrder &&
            snapshot.dracoPrimitives == source.dracoPrimitives,
        "every metadata table survives the snapshot");
    check(snapshot.primitives[0].jointBoundsMin == source.primitives[0].jointBoundsMin &&
            snapshot.primitives[0].jointBoundsMax == source.primitives[0].jointBoundsMax,
        "per-primitive joint bounds survive");
    check(snapshot.materials[0].baseColorTexture.image ==
            source.materials[0].baseColorTexture.image &&
            snapshot.materials[0].baseColorTexture.sampler ==
            source.materials[0].baseColorTexture.sampler &&
            snapshot.materials[0].baseColorTexture.hasTransform ==
            source.materials[0].baseColorTexture.hasTransform &&
            snapshot.materials[0].emissiveStrength == source.materials[0].emissiveStrength,
        "material slots survive with their texture references");
    check(snapshot.images[0].sourceKey == source.images[0].sourceKey &&
            snapshot.images[1].sourceKey == source.images[1].sourceKey &&
            snapshot.images[0].width == 4u && snapshot.images[1].width == 64u &&
            snapshot.images[0].format == mr::asset::ImageFormat::Rgba8 &&
            snapshot.images[1].format == mr::asset::ImageFormat::Bc7,
        "image identity, dimensions and format survive");
    check(snapshot.animations[0].channels[0].sampler.times.size() == 3u &&
            snapshot.animations[0].channels[0].sampler.values.size() == 3u,
        "animation sampler data survives");
    check(snapshot.morphs[0].targetCount == 1u && snapshot.morphs[0].layout ==
            mr::asset::MorphLayout::PositionNormal,
        "morph descriptors survive without their deltas");
    check(snapshot.boundsMin == source.boundsMin && snapshot.boundsMax == source.boundsMax,
        "scene bounds survive");
    check(metadata.bytes == mr::asset::estimateMetadataBytes(snapshot),
        "the recorded metadata size matches a recount");
    check(metadata.bytes > 0u, "the snapshot reports a non-zero metadata size");

    // The copy is what the frame path mutates, so writing through it must not
    // reach the source.
    mr::asset::SceneMetadata mutable1 = metadata;
    mutable1.scene.nodes[0].worldTransform = glm::mat4(2.0f);
    mutable1.scene.primitives[0].boundsMax = glm::vec3(9.0f);
    check(source.nodes[0].worldTransform == snapshot.nodes[0].worldTransform &&
            source.primitives[0].boundsMax == snapshot.primitives[0].boundsMax,
        "mutating a copy of the snapshot leaves both the source and the entry alone");

    const std::string showcase = std::string(MR_ASSET_DIR) + "/models/pbr_showcase.glb";
    Scene loaded;
    std::string error;
    const bool loadedOk = mr::asset::loadGltf(showcase, -1, loaded, error);
    check(loadedOk, "the showcase loads");
    if (!loadedOk || loaded.vertices.empty()) {
        std::fprintf(stderr, "  %s\n", error.c_str());
        return;
    }
    const mr::asset::SceneMetadata loadedMetadata =
        mr::asset::makeSceneMetadata(loaded, 0.0);
    check(loadedMetadata.scene.primitives.size() == loaded.primitives.size() &&
            loadedMetadata.scene.images.size() == loaded.images.size(),
        "a real asset snapshots without losing tables");
    check(loadedMetadata.releasedBytes > loadedMetadata.bytes,
        "a real asset releases more than it retains");
    for (std::size_t i = 0; i < loaded.images.size(); ++i) {
        check(!loadedMetadata.scene.images[i].sourceKey.empty(),
            "every imported image carries a source key");
    }
}

mr::asset::SceneMetadata makeTinyMetadata(std::size_t marker)
{
    Scene scene;
    scene.name = "entry-" + std::to_string(marker);
    scene.vertices.assign(4u, mr::asset::Vertex{});
    return mr::asset::makeSceneMetadata(scene, 0.0);
}

AssetKey makeEntryKey(std::string_view name)
{
    AssetKey key;
    key.id = std::string("k|") + std::string(name);
    key.displayPath = std::string(name) + ".glb";
    return key;
}

void testRegistryLru()
{
    AssetRegistry registry(AssetRegistry::Options{ 3u, 1ull << 40 });
    const AssetKey a = makeEntryKey("a");
    const AssetKey b = makeEntryKey("b");
    const AssetKey c = makeEntryKey("c");
    const AssetKey d = makeEntryKey("d");

    check(registry.find(a) == nullptr, "an empty registry misses");
    check(registry.insert(a, makeTinyMetadata(1), 0u, {}, 1u) != nullptr, "the first insert lands");
    check(registry.insert(b, makeTinyMetadata(2), 0u, {}, 2u) != nullptr, "the second insert lands");
    check(registry.insert(c, makeTinyMetadata(3), 0u, {}, 3u) != nullptr, "the third insert lands");
    check(registry.insert(d, makeTinyMetadata(4), 0u, {}, 4u) != nullptr, "the fourth insert lands");
    check(registry.insert(d, makeTinyMetadata(5), 0u, {}, 5u) == nullptr,
        "re-inserting an existing key is refused");
    check(registry.stats().insertions == 4u && registry.stats().misses == 0u,
        "insertions are counted and are not misses");

    const AssetRegistry::Eviction eviction = registry.evict(d);
    check(eviction.dropped.size() == 1u && eviction.dropped[0].key == a,
        "capacity 3 keeps the displayed entry and the two most recent");
    check(registry.entryCount() == 3u && registry.find(a) == nullptr && registry.find(b) != nullptr,
        "the evicted entry is gone and the rest stay");
    check(registry.stats().evictions == 1u, "the eviction is counted");

    registry.use(c, 10u);
    registry.insert(a, makeTinyMetadata(6), 0u, {}, 11u);
    const AssetRegistry::Eviction second = registry.evict(a);
    check(second.dropped.size() == 1u && second.dropped[0].key == b,
        "touching an entry moves it to the front of the LRU order");

    AssetRegistry single(AssetRegistry::Options{ 1u, 1ull << 40 });
    single.insert(a, makeTinyMetadata(7), 0u, {}, 1u);
    single.insert(b, makeTinyMetadata(8), 0u, {}, 2u);
    const AssetRegistry::Eviction onlyOne = single.evict(b);
    check(onlyOne.dropped.size() == 1u && onlyOne.dropped[0].key == a &&
            single.entryCount() == 1u && single.find(b) != nullptr,
        "capacity 1 retains nothing beyond the displayed entry");
    const AssetRegistry::Eviction otherWay = single.evict(a);
    check(otherWay.dropped.empty() && single.entryCount() == 1u,
        "the displayed entry is never evicted, even by capacity 1");

    AssetRegistry pinned(AssetRegistry::Options{ 2u, 1ull << 40 });
    pinned.insert(a, makeTinyMetadata(9), 0u, {}, 1u);
    pinned.setPinned(a, true);
    pinned.insert(b, makeTinyMetadata(10), 0u, {}, 2u);
    pinned.insert(c, makeTinyMetadata(11), 0u, {}, 3u);
    const AssetRegistry::Eviction guarded = pinned.evict(c);
    check(guarded.dropped.size() == 1u && guarded.dropped[0].key == b,
        "a pinned entry survives eviction while an unpinned one goes");
    check(pinned.find(a) != nullptr && pinned.find(b) == nullptr && pinned.find(c) != nullptr,
        "capacity stops at the protected entries");

    AssetRegistry copied = pinned;
    check(copied.entryCount() == 2u && copied.find(a) != nullptr && copied.find(c) != nullptr,
        "a copied registry carries its entries and their pinned flags");
    copied.setPinned(a, false);
    copied.insert(b, makeTinyMetadata(12), 0u, {}, 4u);
    const AssetRegistry::Eviction fromCopy = copied.evict(b);
    check(fromCopy.dropped.size() == 1u && fromCopy.dropped[0].key == a &&
            copied.entryCount() == 2u,
        "a copied registry evicts by the same capacity rule");
    check(pinned.find(b) == nullptr && pinned.entryCount() == 2u,
        "evicting from the copy leaves the original alone");
}

void testRegistryBudget()
{
    AssetRegistry registry(AssetRegistry::Options{ 8u, 10u * kMiB });
    const AssetKey a = makeEntryKey("a");
    const AssetKey b = makeEntryKey("b");
    const AssetKey c = makeEntryKey("c");
    registry.insert(a, makeTinyMetadata(1), 4u * kMiB, {}, 1u);
    registry.insert(b, makeTinyMetadata(2), 4u * kMiB, {}, 2u);
    registry.insert(c, makeTinyMetadata(3), 4u * kMiB, {}, 3u);
    check(registry.geometryBytes() == 12u * kMiB, "geometry bytes are accounted per entry");

    const AssetRegistry::Eviction eviction = registry.evict(c);
    check(eviction.dropped.size() == 1u && eviction.dropped[0].key == a,
        "the GPU budget evicts the least recently used entry");
    check(registry.geometryBytes() == 8u * kMiB && registry.entryCount() == 2u,
        "the budget is met after one eviction");

    AssetRegistry tight(AssetRegistry::Options{ 8u, 1u * kMiB });
    const AssetKey big = makeEntryKey("big");
    tight.insert(big, makeTinyMetadata(4), 32u * kMiB, {}, 1u);
    const AssetRegistry::Eviction none = tight.evict(big);
    check(none.dropped.empty() && tight.entryCount() == 1u,
        "an oversized displayed entry cannot be evicted, so the budget is simply missed");

    AssetRegistry zeroed(AssetRegistry::Options{ 8u, 0u });
    zeroed.insert(a, makeTinyMetadata(5), 4u * kMiB, {}, 1u);
    zeroed.insert(b, makeTinyMetadata(6), 4u * kMiB, {}, 2u);
    const AssetRegistry::Eviction everything = zeroed.evict(b);
    check(everything.dropped.size() == 1u && zeroed.entryCount() == 1u &&
            zeroed.geometryBytes() == 4u * kMiB,
        "a zero budget keeps only the displayed entry, like --no-asset-registry");

    AssetRegistry withViews(AssetRegistry::Options{ 2u, 100u * kMiB });
    withViews.insert(a, makeTinyMetadata(7), 1u * kMiB,
        { AssetRegistry::ViewRef{ "v1", 8u * kMiB } }, 1u);
    withViews.insert(b, makeTinyMetadata(8), 1u * kMiB,
        { AssetRegistry::ViewRef{ "v1", 8u * kMiB }, AssetRegistry::ViewRef{ "v2", 2u * kMiB } }, 2u);
    check(withViews.viewBytes("v1") == 8u * kMiB && withViews.viewRefs("v1") == 2u &&
            withViews.viewBytes() == 10u * kMiB,
        "a shared view is counted once but referenced twice");
    check(withViews.retainedBytes() ==
            withViews.metadataBytes() + 2u * kMiB + 10u * kMiB,
        "retained bytes are metadata plus geometry plus unique views");
}

void testRegistryViews()
{
    AssetRegistry registry(AssetRegistry::Options{ 3u, 1ull << 40 });
    check(registry.retainView("v1", 1024u), "the first retain creates the view");
    check(!registry.retainView("v1", 1024u), "a second retain shares the existing view");
    check(registry.viewRefs("v1") == 2u && registry.viewBytes("v1") == 1024u &&
            registry.viewBytes() == 1024u,
        "the shared view keeps one size and two holders");
    check(registry.stats().sharedViews == 1u, "a share is counted once");
    check(!registry.releaseView("v1"), "releasing one holder does not free the view");
    check(registry.viewRefs("v1") == 1u, "the reference count drops");
    check(registry.releaseView("v1"), "the last release reports the view is free");
    check(registry.viewRefs("v1") == 0u && registry.viewBytes("v1") == 0u &&
            registry.viewBytes() == 0u,
        "a freed view leaves no accounting behind");
    check(!registry.releaseView("v1"), "releasing an unknown view is not a free");
    check(registry.retainView("v1", 2048u) && registry.viewBytes("v1") == 2048u,
        "a freed token can be created again with its own size");

    const AssetKey a = makeEntryKey("a");
    const AssetKey b = makeEntryKey("b");
    AssetRegistry scoped(AssetRegistry::Options{ 2u, 1ull << 40 });
    scoped.insert(a, makeTinyMetadata(1), 0u,
        { AssetRegistry::ViewRef{ "s", 4096u }, AssetRegistry::ViewRef{ "u", 512u } }, 1u);
    check(scoped.viewRefs("s") == 1u && scoped.viewBytes() == 4608u,
        "inserting an entry retains its views");
    scoped.insert(b, makeTinyMetadata(2), 0u, { AssetRegistry::ViewRef{ "s", 4096u } }, 2u);
    check(scoped.viewRefs("s") == 2u && scoped.viewBytes() == 4608u,
        "a second entry sharing a view does not grow the view bytes");

    scoped.setOptions(AssetRegistry::Options{ 1u, 1ull << 40 });
    const AssetRegistry::Eviction eviction = scoped.evict(b);
    check(eviction.dropped.size() == 1u && eviction.dropped[0].key == a,
        "tightening capacity evicts the older entry");
    check(eviction.viewsFreed.size() == 1u && eviction.viewsFreed[0] == "u",
        "only the view nobody else holds is reported free");
    check(scoped.viewRefs("s") == 1u && scoped.viewRefs("u") == 0u,
        "the shared view keeps the surviving holder");
    check(scoped.viewBytes() == 4096u, "the freed view's bytes leave the total");
    check(scoped.find(a) == nullptr && scoped.find(b) != nullptr,
        "evicted entries are removed from the table");
}

}

int main()
{
    testNormalizePath();
    testUnderRoot();
    testAssetKey();
    testSceneRequestKey();
    testSceneMetadata();
    testRegistryLru();
    testRegistryBudget();
    testRegistryViews();

    if (failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    std::printf("all registry checks passed\n");
    return 0;
}
