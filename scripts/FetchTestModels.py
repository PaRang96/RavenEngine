"""Fetches the Khronos glTF test models for M8 (docs/VisualQualityDesign.md, V-E) into
Games/Samples/Content/External/Khronos, which git ignores: about 118 MB, so they never enter the repository.

Every file comes from one pinned commit of KhronosGroup/glTF-Sample-Assets and is checked against its git
blob ID before it is kept; files already present and intact are not downloaded again. Each model keeps its
LICENSE.md beside it: Metal-Rough Spheres and Sponza are CC-BY 4.0 (name the authors when showing them),
Flight Helmet and Toy Car are CC0.

    python scripts/FetchTestModels.py [--tool <RavenSceneTool.exe>]

Every model gets a sidecar with an ID derived from its path. With --tool, each model is then imported
(RavenSceneTool import-model), which writes its part table, its material files and its embedded images, all
with IDs derived from the model's, so every checkout draws the same scenes.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import urllib.request
import uuid

ROOT = Path(__file__).resolve().parent.parent
DESTINATION = ROOT / "Games/Samples/Content/External/Khronos"
COMMIT = "e124e8d8d7330a5372bc2b4d00d39a4a9d7997ea"
SOURCE = f"https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/{COMMIT}/"
# (repository path, bytes, git blob ID) at COMMIT.
FILES = [
    ("Models/FlightHelmet/LICENSE.md", 775, "bc41c0c343eb60d43dcea661405c0184988e30f2"),
    ("Models/FlightHelmet/glTF/FlightHelmet.bin", 3227148, "3a878be10d32ec4eb4ab4c37b781792abe94a332"),
    ("Models/FlightHelmet/glTF/FlightHelmet.gltf", 18698, "03b53b40cffe79b6b6647af7a51c37c4abfabf9b"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_GlassPlasticMat_BaseColor.png", 2306649, "6d8e33b53dc0f7676a175c0aeb43cc71c8f006cb"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_GlassPlasticMat_Normal.png", 2648815, "25aa956368b82bd3368259b6283c0f087b236cee"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_GlassPlasticMat_OcclusionRoughMetal.png", 3696183, "01ff83ed9cb29ed84466aa20db37bcbb81b6f0f8"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LeatherPartsMat_BaseColor.png", 5478748, "693a01d35c260d030d7c5bdd1f9bd3ff1c140401"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LeatherPartsMat_Normal.png", 5675531, "5d2d37bbeba9e46e7f6c5234a6ab75cd601fcdf7"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LeatherPartsMat_OcclusionRoughMetal.png", 4375686, "72ea477505d6614dec6e7193eba63585272a67e2"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LensesMat_BaseColor.png", 696304, "d2dd7873f05af6363d48a1810b5bb80d97f393b1"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LensesMat_Normal.png", 5575, "3989a09819f1e50550d76a93082417ccd98e4ef9"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_LensesMat_OcclusionRoughMetal.png", 601603, "372a426ddd7832e6a99f8ee86a08e0100ddeb5ed"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_MetalPartsMat_BaseColor.png", 2680488, "908a88b4a6bf151e0fcd93cbb6ed723f5ffcbb46"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_MetalPartsMat_Normal.png", 3273483, "191ef7ef0c22a59a5e86ad181c9ca7e90769c49e"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_MetalPartsMat_OcclusionRoughMetal.png", 2976508, "95075d80991d015d094330ab5a5d0e68113f90f4"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_RubberWoodMat_BaseColor.png", 3594300, "02dff40201fc3133a2d356a71fbfe6c8af001553"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_RubberWoodMat_Normal.png", 3327566, "c3e6f7906eae6547997f11f23bb8c38586cb7741"),
    ("Models/FlightHelmet/glTF/FlightHelmet_Materials_RubberWoodMat_OcclusionRoughMetal.png", 3809284, "6ce3f642ca76811a7b121b8ba87344222799d19d"),
    ("Models/MetalRoughSpheres/LICENSE.md", 787, "af632bc70d0e6f9fb59aef2d3004cdb1a18e0db9"),
    ("Models/MetalRoughSpheres/glTF-Binary/MetalRoughSpheres.glb", 11221356, "4118e60506529f6470206593dbf6cb49bf566bec"),
    ("Models/Sponza/LICENSE.md", 720, "eb26fd70b92c95f1226e7cb05123e96d29f984ac"),
    ("Models/Sponza/glTF/10381718147657362067.jpg", 881980, "e49b8b12468323f8293f9c7e65b2f6f6c5debddd"),
    ("Models/Sponza/glTF/10388182081421875623.jpg", 917202, "254626b440670950cd9f1f949245490545ff4b67"),
    ("Models/Sponza/glTF/11474523244911310074.jpg", 1079152, "f2cf424e0c27d4c209ee5fabadc10a673763d141"),
    ("Models/Sponza/glTF/11490520546946913238.jpg", 321375, "4174770a63aea6e0a86ade5ea0aae6b7b8fcca10"),
    ("Models/Sponza/glTF/11872827283454512094.jpg", 668962, "fd4136f46878b129b0a2207d79a8b2a7de165cd0"),
    ("Models/Sponza/glTF/11968150294050148237.jpg", 530384, "db25cc6c67d36037210e96bb1998c3fa9fc0cc1c"),
    ("Models/Sponza/glTF/1219024358953944284.jpg", 329124, "4f3fe654ee3d576225ff7253c5b8704873d95ac4"),
    ("Models/Sponza/glTF/12501374198249454378.jpg", 418235, "79276b204b3e251353474952590b6155993011eb"),
    ("Models/Sponza/glTF/13196865903111448057.jpg", 281980, "cdf1eaee667bafe2408729367784020603be9b9d"),
    ("Models/Sponza/glTF/13824894030729245199.jpg", 313460, "8410fd7731f9573d653aebd9b07c637a0048f5a3"),
    ("Models/Sponza/glTF/13982482287905699490.jpg", 347538, "2c938a4ca239ab36f574190f98d6b1fab4aa5311"),
    ("Models/Sponza/glTF/14118779221266351425.jpg", 1611314, "f385e6b40ce7d88eac659b05a853252e77f6cc1c"),
    ("Models/Sponza/glTF/14170708867020035030.jpg", 140738, "51f9d064c23fbf7b25c4782262bf7e6bd6ecf542"),
    ("Models/Sponza/glTF/14267839433702832875.jpg", 711217, "5e7b1c37f820403e6cc13657bb2ecb9542a24ceb"),
    ("Models/Sponza/glTF/14650633544276105767.jpg", 521947, "64e58dc2c87a53417de0037b4a5814f9addbf2aa"),
    ("Models/Sponza/glTF/15295713303328085182.jpg", 520162, "80c8b28b48d4a0c2680eeb49942b9f0cc38bca1a"),
    ("Models/Sponza/glTF/15722799267630235092.jpg", 560258, "079c22c5620950ca00c742b2c7e3ddc6656406d8"),
    ("Models/Sponza/glTF/16275776544635328252.png", 1077432, "987e8d03ad1da1542575108d6bcd8b90307bba03"),
    ("Models/Sponza/glTF/16299174074766089871.jpg", 322693, "578484f29ca71f95394e204e06a40c907ae324a1"),
    ("Models/Sponza/glTF/16885566240357350108.jpg", 12575, "82bd131e1e23feff2424b7895c3f017a61a3b244"),
    ("Models/Sponza/glTF/17556969131407844942.jpg", 370061, "8b7b6ded422f2c73a70591d0cb50b92b603fdae6"),
    ("Models/Sponza/glTF/17876391417123941155.jpg", 1151448, "662ac2e84cde764c45c1d78aa7f244e8aa78a216"),
    ("Models/Sponza/glTF/2051777328469649772.jpg", 206618, "16bdb11d115e26aa5042108f2285b38d2a1e3332"),
    ("Models/Sponza/glTF/2185409758123873465.jpg", 780166, "6740aee73530d43e22696fcea094be3c4944356a"),
    ("Models/Sponza/glTF/2299742237651021498.jpg", 772672, "93e4c860c93868c0d7bf21108ba180e910f55fc1"),
    ("Models/Sponza/glTF/2374361008830720677.jpg", 852079, "393a02897d98ecaa8221e0a6b398c583c670b9eb"),
    ("Models/Sponza/glTF/2411100444841994089.jpg", 399963, "e0fe74c0480e840a0ee7caf7e8031bf4dd31d770"),
    ("Models/Sponza/glTF/2775690330959970771.jpg", 785678, "a715d92c478b7ddde38a26e56db7ead4de2b9dd7"),
    ("Models/Sponza/glTF/2969916736137545357.jpg", 822373, "d4c22138b90fd3f004718b3ad4f52f301442578f"),
    ("Models/Sponza/glTF/332936164838540657.jpg", 852079, "393a02897d98ecaa8221e0a6b398c583c670b9eb"),
    ("Models/Sponza/glTF/3371964815757888145.jpg", 682743, "5d7e258890688e6205d37890bb3d5ca92bd44f14"),
    ("Models/Sponza/glTF/3455394979645218238.jpg", 551432, "c91c7956e866e452f27c121bd7ecc105e4f18da9"),
    ("Models/Sponza/glTF/3628158980083700836.jpg", 527788, "75884009982c8bbbc94df6076f703a43858147b1"),
    ("Models/Sponza/glTF/3827035219084910048.jpg", 608394, "0a7b892cf8b2c4ddeae3901c93938a52e4f60a9b"),
    ("Models/Sponza/glTF/4477655471536070370.jpg", 211322, "3b463b27cd9de857310dbe2e9fbf37659dcb1b14"),
    ("Models/Sponza/glTF/4601176305987539675.jpg", 1043152, "3fca97a404598ea5aa6abc9b9f59433a103fc01d"),
    ("Models/Sponza/glTF/466164707995436622.jpg", 486634, "d65b8f3c45068614b30985af6202192c44db8cb4"),
    ("Models/Sponza/glTF/4675343432951571524.jpg", 764529, "14dd8f9e551dd92a13ffe19e80b202cd385220f4"),
    ("Models/Sponza/glTF/4871783166746854860.jpg", 570081, "dd777519519b41d00df6bda5b056819522cfd944"),
    ("Models/Sponza/glTF/4910669866631290573.jpg", 1043152, "3fca97a404598ea5aa6abc9b9f59433a103fc01d"),
    ("Models/Sponza/glTF/4975155472559461469.jpg", 399027, "43aee7b9b93f214e83b3957caba2b11792348336"),
    ("Models/Sponza/glTF/5061699253647017043.png", 2427921, "8b690c363fa467a6acc232439606c43978150936"),
    ("Models/Sponza/glTF/5792855332885324923.jpg", 564801, "c965353acdf76db7d9b51f0a2da0bd5d164884c4"),
    ("Models/Sponza/glTF/5823059166183034438.jpg", 573157, "1873401fbee770d55436e796a82ac30131cd90d5"),
    ("Models/Sponza/glTF/6047387724914829168.jpg", 518310, "d9b3ccaa5de3c1947d45a5f4465467a7aa9f4d96"),
    ("Models/Sponza/glTF/6151467286084645207.jpg", 643517, "1714a852546944fab0d4399efa15c69c78c0c857"),
    ("Models/Sponza/glTF/6593109234861095314.jpg", 1043152, "3fca97a404598ea5aa6abc9b9f59433a103fc01d"),
    ("Models/Sponza/glTF/6667038893015345571.jpg", 703420, "2a79121d938c1d7a079551667a5973f2134eaaeb"),
    ("Models/Sponza/glTF/6772804448157695701.jpg", 599959, "d3619afe0feac0983f8bf6fe717d2a9039cf0325"),
    ("Models/Sponza/glTF/7056944414013900257.jpg", 852079, "393a02897d98ecaa8221e0a6b398c583c670b9eb"),
    ("Models/Sponza/glTF/715093869573992647.jpg", 280745, "e56a2822547144c2f68ab42fa9ccad166a46ee49"),
    ("Models/Sponza/glTF/7268504077753552595.jpg", 572245, "15a6d7dfc6b7254a8951bccf25446fbf5e7897fc"),
    ("Models/Sponza/glTF/7441062115984513793.jpg", 665796, "e571d401ced3e00ad9fdd77e21492581c695c44e"),
    ("Models/Sponza/glTF/755318871556304029.jpg", 302363, "f2afed3cd3fd3803a08d32bb0f6ee1421bda708a"),
    ("Models/Sponza/glTF/759203620573749278.jpg", 509411, "8a2170c960a8e61a28d7575393bdee835b5b96df"),
    ("Models/Sponza/glTF/7645212358685992005.jpg", 656995, "ee067215721f41b078608d953aa84fc47f766aa9"),
    ("Models/Sponza/glTF/7815564343179553343.jpg", 623144, "11948eee5834d516f13e8fa981cd871c098d0c96"),
    ("Models/Sponza/glTF/8006627369776289000.png", 1225157, "ba5f65519c18c288c8b58d0572415f3ad1cbf99d"),
    ("Models/Sponza/glTF/8051790464816141987.jpg", 260119, "6e0501522007d07d05b28fbaeaf54ff65b6ce308"),
    ("Models/Sponza/glTF/8114461559286000061.jpg", 193077, "58be9bcee57134c796897a04496c5b8f44e9b970"),
    ("Models/Sponza/glTF/8481240838833932244.jpg", 531156, "207a7a6cc33e11acd39633c97c87bb05bf5c4714"),
    ("Models/Sponza/glTF/8503262930880235456.jpg", 104626, "f3423ebee2ace0489f7b7d8a037dcec4336cbc9e"),
    ("Models/Sponza/glTF/8747919177698443163.jpg", 872255, "3c3d983ff42de98687f436984e1de7244a8ada38"),
    ("Models/Sponza/glTF/8750083169368950601.jpg", 362437, "48a46dfcb5727a2911304d62ce670801c0ffdb71"),
    ("Models/Sponza/glTF/8773302468495022225.jpg", 413837, "4647a44e6059fdca58de9fbedccc56b9751ea75e"),
    ("Models/Sponza/glTF/8783994986360286082.jpg", 388462, "6839be4a8bb6659eb9d15d24fbae7f5a4ca03ec2"),
    ("Models/Sponza/glTF/9288698199695299068.jpg", 1044330, "dba904f11b17f78104c51f2dd8222ef1cf655446"),
    ("Models/Sponza/glTF/9916269861720640319.jpg", 608687, "bfe9d287d7cf7fabd1011372870c6598236960f0"),
    ("Models/Sponza/glTF/Sponza.bin", 9528220, "caa2a36d0309aa985adadd879991a4b3399c4ef4"),
    ("Models/Sponza/glTF/Sponza.gltf", 167176, "02252eba518f40cce4b36d45000c7f21139e5494"),
    ("Models/Sponza/glTF/white.png", 951, "0851a35f7e27a14f7dd415dae9b5b814c6366be2"),
    ("Models/ToyCar/LICENSE.md", 911, "26aa3eaadb7305860a5de8f71bbb0f3d8d541f29"),
    ("Models/ToyCar/glTF-Binary/ToyCar.glb", 5422412, "6b3eaab83218894ab27bcf48fcc9a0f7a04be45e"),
]


def blob_id(data):
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def target(path):
    # Models/<Model>/<variant>/<file> lands in <Model>/<file>; the license sits beside the model.
    parts = Path(path).parts
    return DESTINATION / parts[1] / Path(*parts[3:]) if len(parts) > 3 else DESTINATION / parts[1] / parts[2]


# Sidecar IDs derive from the file's path under the destination, so every checkout gets the same IDs.
SIDECAR_NAMESPACE = uuid.UUID("5d2f7c0e-8a41-4b6e-9f3d-1c7a2e9b4f60")


def stable_id(relative):
    # Raven asset IDs are UUIDv4 in form: the name-based hash with the version-4 and RFC variant bits set.
    return uuid.UUID(bytes=uuid.uuid5(SIDECAR_NAMESPACE, relative).bytes, version=4)


def write_model_sidecars():
    """A model sidecar for each .gltf and .glb, once: the importer adds its part table later."""
    models = []
    for model in sorted(DESTINATION.rglob("*")):
        if model.suffix.lower() not in (".gltf", ".glb"):
            continue
        sidecar = model.with_name(model.name + ".ravenasset")
        if not sidecar.is_file():
            sidecar.write_text(f"raven-asset 1\nid {stable_id(model.relative_to(DESTINATION).as_posix())}\nkind mesh\n",
                               encoding="utf-8", newline="\n")
        models.append(model)
    return models


def write_sidecars():
    """Gives every image a texture sidecar (docs/AssetSystem.md): sRGB when a model's glTF uses it as a
    base color or emissive map, linear otherwise (normal, occlusion, roughness and metallic maps)."""
    srgb = set()
    for gltf in DESTINATION.rglob("*.gltf"):
        document = json.loads(gltf.read_text(encoding="utf-8"))
        textures = document.get("textures", [])
        images = document.get("images", [])
        def image_of(info):
            source = textures[info["index"]].get("source") if info and info.get("index", -1) < len(textures) else None
            uri = images[source].get("uri") if source is not None and source < len(images) else None
            return (gltf.parent / uri).resolve() if uri else None
        for material in document.get("materials", []):
            pbr = material.get("pbrMetallicRoughness", {})
            for info in (pbr.get("baseColorTexture"), material.get("emissiveTexture")):
                if (image := image_of(info)) is not None:
                    srgb.add(image)
    written = 0
    for image in sorted(DESTINATION.rglob("*")):
        if image.suffix.lower() not in (".png", ".jpg", ".jpeg"):
            continue
        sidecar = image.with_name(image.name + ".ravenasset")
        identity = stable_id(image.relative_to(DESTINATION).as_posix())
        space = "srgb" if image.resolve() in srgb else "linear"
        text = f"raven-asset 1\nid {identity}\nkind texture\ncolor-space {space}\n"
        if not sidecar.is_file() or sidecar.read_text(encoding="utf-8") != text:
            sidecar.write_text(text, encoding="utf-8", newline="\n")
            written += 1
    return written


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tool", type=Path, help="RavenSceneTool to import the models with")
    args = parser.parse_args()
    fetched = kept = 0
    for path, size, blob in FILES:
        destination = target(path)
        if destination.is_file() and blob_id(destination.read_bytes()) == blob:
            kept += 1
            continue
        request = urllib.request.Request(SOURCE + path, headers={"User-Agent": "raven-fetch-test-models"})
        with urllib.request.urlopen(request, timeout=120) as response:
            data = response.read()
        if len(data) != size or blob_id(data) != blob:
            raise SystemExit(f"{path} does not match the pinned commit; nothing was kept for it")
        destination.parent.mkdir(parents=True, exist_ok=True)
        with tempfile.NamedTemporaryFile(dir=destination.parent, delete=False) as temporary:
            temporary.write(data)
        os.replace(temporary.name, destination)
        fetched += 1
    sidecars = write_sidecars()
    models = write_model_sidecars()
    print(f"Khronos test models: {fetched} files fetched, {kept} already present, {sidecars} sidecars written, in "
          f"{DESTINATION}")
    if args.tool:
        content = ROOT / "Games/Samples/Content"
        for model in models:
            subprocess.run([str(args.tool), str(content), "import-model", model.relative_to(content).as_posix()], check=True)


if __name__ == "__main__":
    main()
