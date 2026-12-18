"""Functions used to generate source files during build time"""

import os.path

from methods import compress_buffer, format_buffer, generated_wrapper, print_error, to_raw_cstring


class RDHeaderStruct:
    def __init__(self):
        self.vertex_lines = []
        self.fragment_lines = []
        self.compute_lines = []
        self.raygen_lines = []
        self.any_hit_lines = []
        self.closest_hit_lines = []
        self.miss_lines = []
        self.intersection_lines = []
        self.task_lines = []
        self.mesh_lines = []

        self.vertex_included_files = []
        self.fragment_included_files = []
        self.compute_included_files = []
        self.raygen_included_files = []
        self.any_hit_included_files = []
        self.closest_hit_included_files = []
        self.miss_included_files = []
        self.intersection_included_files = []
        self.task_included_files = []
        self.mesh_included_files = []

        self.reading = ""
        self.line_offset = 0
        self.vertex_offset = 0
        self.fragment_offset = 0
        self.compute_offset = 0
        self.raygen_offset = 0
        self.any_hit_offset = 0
        self.closest_hit_offset = 0
        self.miss_offset = 0
        self.intersection_offset = 0
        self.task_offset = 0
        self.mesh_offset = 0


RD_STAGE_NAMES = (
    "vertex",
    "fragment",
    "compute",
    "raygen",
    "any_hit",
    "closest_hit",
    "miss",
    "intersection",
    "task",
    "mesh",
)


def include_file_in_rd_header(filename: str, header_data: RDHeaderStruct, depth: int) -> RDHeaderStruct:
    with open(filename, "r", encoding="utf-8") as fs:
        line = fs.readline()

        while line:
            index = line.find("//")
            if index != -1:
                line = line[:index]

            matched_stage = None
            for stage in RD_STAGE_NAMES:
                if f"#[{stage}]" in line:
                    matched_stage = stage
                    break
            if matched_stage is not None:
                header_data.reading = matched_stage
                line = fs.readline()
                header_data.line_offset += 1
                setattr(header_data, f"{matched_stage}_offset", header_data.line_offset)
                continue

            while "#include " in line:
                includeline = line.replace("#include ", "").strip()[1:-1]
                if includeline.startswith("thirdparty/"):
                    included_file = os.path.relpath(includeline)
                else:
                    included_file = os.path.relpath(os.path.dirname(filename) + "/" + includeline)

                stage = header_data.reading
                if stage in RD_STAGE_NAMES:
                    inc_list = getattr(header_data, f"{stage}_included_files")
                    if included_file not in inc_list:
                        inc_list += [included_file]
                        if include_file_in_rd_header(included_file, header_data, depth + 1) is None:
                            print_error(f'In file "{filename}": #include "{includeline}" could not be found!"')

                line = fs.readline()

            line = line.replace("\r", "").replace("\n", "")
            if header_data.reading in RD_STAGE_NAMES:
                getattr(header_data, f"{header_data.reading}_lines").append(line)

            line = fs.readline()
            header_data.line_offset += 1

    return header_data


def build_rd_header(filename: str, shader: str) -> None:
    include_file_in_rd_header(shader, header_data := RDHeaderStruct(), 0)
    class_name = os.path.basename(shader).replace(".glsl", "").title().replace("_", "").replace(".", "") + "ShaderRD"

    if (
        header_data.raygen_lines
        or header_data.any_hit_lines
        or header_data.closest_hit_lines
        or header_data.miss_lines
        or header_data.intersection_lines
    ):  # Raytracing
        setup_function = "setup_raytracing"
        stages = [
            header_data.raygen_lines or None,
            header_data.any_hit_lines or None,
            header_data.closest_hit_lines or None,
            header_data.miss_lines or None,
            header_data.intersection_lines or None,
        ]
    elif header_data.compute_lines:  # Compute
        setup_function = "setup"
        stages = [None, None, header_data.compute_lines]
    elif header_data.task_lines or header_data.mesh_lines:
        setup_function = "setup_mesh"
        stages = [
            header_data.task_lines or None,
            header_data.mesh_lines or None,
            header_data.fragment_lines or None,
        ]
    else:  # Vertex/Fragment
        setup_function = "setup"
        stages = [header_data.vertex_lines, header_data.fragment_lines, None]

    # Store the code of all stages in a single compressed buffer, as null-terminated strings.
    buffer = b""
    setup_args = []
    for lines in stages:
        if lines is None:
            setup_args.append("nullptr")
        else:
            setup_args.append(f"_code.get_data() + {len(buffer)}")
            buffer += "\n".join(lines).encode() + b"\n\0"
    compressed = compress_buffer(buffer)

    with generated_wrapper(filename) as file:
        file.write(f"""\
#include "servers/rendering/renderer_rd/shader_rd.h"

class {class_name} : public ShaderRD {{
public:
	{class_name}() {{
		static const uint8_t _code_compressed[] = {{
			{format_buffer(compressed, 3)}
		}};
		const CharString _code = _decompress_code(_code_compressed, {len(compressed)}, {len(buffer)});

		{setup_function}({", ".join(setup_args)}, "{class_name}");
	}}
}};
""")


def build_rd_headers(target, source, env):
    env.NoCache(target)
    for src in source:
        build_rd_header(f"{src}.gen.h", str(src))


class RAWHeaderStruct:
    def __init__(self):
        self.code = ""


def include_file_in_raw_header(filename: str, header_data: RAWHeaderStruct, depth: int) -> None:
    with open(filename, "r", encoding="utf-8") as fs:
        line = fs.readline()

        while line:
            while line.find("#include ") != -1:
                includeline = line.replace("#include ", "").strip()[1:-1]

                included_file = os.path.relpath(os.path.dirname(filename) + "/" + includeline)
                include_file_in_raw_header(included_file, header_data, depth + 1)

                line = fs.readline()

            header_data.code += line
            line = fs.readline()


def build_raw_header(filename: str, shader: str) -> None:
    include_file_in_raw_header(shader, header_data := RAWHeaderStruct(), 0)

    with generated_wrapper(filename) as file:
        file.write(f"""\
static const char {os.path.basename(shader).replace(".glsl", "_shader_glsl")}[] = {{
{to_raw_cstring(header_data.code)}
}};
""")


def build_raw_headers(target, source, env):
    env.NoCache(target)
    for src in source:
        build_raw_header(f"{src}.gen.h", str(src))
