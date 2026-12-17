def can_build(env, platform):
    return True


def configure(env):
    pass


def is_enabled():
    return True


def get_doc_classes():
    return [
        "GardenAmbientOcclusion",
        "GardenImpostorBaker",
        "GardenSceneryBaker",
        "GardenSceneryGeometry",
        "GardenSceneryMesh",
        "GardenTextureBaker",
    ]


def get_doc_path():
    return "doc_classes"
