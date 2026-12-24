extends SceneTree
# Dense hair cards seen close up: many thin alpha-blended cards with a strand texture, a few millimetres apart,
# each a little rotated. Measures how visible the transparency grid's tiles are in the picture.
#   godot --path <project> --rendering-method forward_plus --script res://oit_blocky.gd -- --out=DIR [--size=WxH] [--cards=120]
# For each setting it prints the tile-edge ratio: the mean step in brightness across the lines where 6-pixel tiles
# meet, divided by the mean step between other neighbouring pixels. 1.0 means no grid is visible.

var viewport: SubViewport
var camera: Camera3D
var out_directory := ""
var size := Vector2i(1836, 1140)
var card_count := 120
var tilt_degrees := 0.0


func argument(prefix: String, fallback: String) -> String:
	for a in OS.get_cmdline_user_args():
		if a.begins_with(prefix):
			return a.substr(prefix.length())
	return fallback


## Strands running along v with soft edges and gaps, as a hair card atlas has.
func strand_texture() -> ImageTexture:
	var random := RandomNumberGenerator.new()
	random.seed = 20261224
	var width := 512
	var height := 512
	var alpha := PackedFloat32Array()
	alpha.resize(width)
	var image := Image.create(width, height, true, Image.FORMAT_RGBA8)
	var strands := []
	for i in 70:
		strands.append([random.randf() * width, 1.5 + random.randf() * 3.0, 0.45 + random.randf() * 0.5, random.randf() * TAU, 2.0 + random.randf() * 6.0])
	for y in height:
		var v := float(y) / height
		for x in width:
			alpha[x] = 0.0
		for s in strands:
			var centre: float = s[0] + sin(v * TAU + s[3]) * s[4]
			var half: float = s[1] * (1.0 - 0.6 * v)
			for x in range(int(centre - half - 2), int(centre + half + 3)):
				var wrapped := posmod(x, width)
				var d := absf(x - centre)
				alpha[wrapped] = maxf(alpha[wrapped], s[2] * clampf((half + 1.0 - d) / 2.0, 0.0, 1.0))
		for x in width:
			image.set_pixel(x, y, Color(1, 1, 1, alpha[x]))
	image.generate_mipmaps()
	return ImageTexture.create_from_image(image)


func build_cards(parent: Node3D) -> void:
	var random := RandomNumberGenerator.new()
	random.seed = 7
	var texture := strand_texture()
	for i in card_count:
		var mesh := QuadMesh.new()
		mesh.size = Vector2(0.16, 0.22)
		var m := StandardMaterial3D.new()
		m.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
		m.cull_mode = BaseMaterial3D.CULL_DISABLED
		m.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
		var shade := (0.75 + 0.25 * random.randf()) * (1.0 if tilt_degrees == 0.0 or i % 3 != 0 else 0.25)  # with a tilt, every third card is dark, as roots are
		m.albedo_color = Color(0.55 * shade, 0.38 * shade, 0.2 * shade, 1.0)
		m.albedo_texture = texture
		m.texture_filter = BaseMaterial3D.TEXTURE_FILTER_LINEAR_WITH_MIPMAPS
		m.uv1_scale = Vector3(1.0, 1.0, 1.0)
		m.uv1_offset = Vector3(random.randf(), 0, 0)
		var instance := MeshInstance3D.new()
		instance.mesh = mesh
		instance.material_override = m
		instance.position = Vector3(random.randf_range(-0.03, 0.03), random.randf_range(-0.02, 0.02), -0.003 * i)
		instance.rotation = Vector3(deg_to_rad(tilt_degrees + random.randf_range(-12, 12)), deg_to_rad(random.randf_range(-12, 12)), deg_to_rad(random.randf_range(-20, 20)))
		parent.add_child(instance)


func frames(count: int) -> void:
	for i in count:
		await process_frame


func luminance(c: Color) -> float:
	return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b


## Mean brightness step across 6-pixel tile lines over the mean step elsewhere, in the middle of the picture.
func tile_edge_ratio(image: Image, period: int) -> float:
	var on_edge := 0.0
	var on_count := 0
	var off_edge := 0.0
	var off_count := 0
	var x0 := int(size.x * 0.3)
	var x1 := int(size.x * 0.7)
	var y0 := int(size.y * 0.25)
	var y1 := int(size.y * 0.75)
	for y in range(y0, y1, 2):
		var previous := luminance(image.get_pixel(x0 - 1, y))
		for x in range(x0, x1):
			var value := luminance(image.get_pixel(x, y))
			var step := absf(value - previous)
			if x % period == 0:
				on_edge += step
				on_count += 1
			else:
				off_edge += step
				off_count += 1
			previous = value
	for x in range(x0, x1, 2):
		var previous := luminance(image.get_pixel(x, y0 - 1))
		for y in range(y0, y1):
			var value := luminance(image.get_pixel(x, y))
			var step := absf(value - previous)
			if y % period == 0:
				on_edge += step
				on_count += 1
			else:
				off_edge += step
				off_count += 1
			previous = value
	return (on_edge / on_count) / maxf(off_edge / off_count, 1e-6)


## Mean and 99th-percentile-like largest channel difference of 255 between two pictures, on a grid.
func difference(a: Image, b: Image) -> float:
	var total := 0.0
	var count := 0
	for y in range(int(size.y * 0.25), int(size.y * 0.75), 3):
		for x in range(int(size.x * 0.3), int(size.x * 0.7), 3):
			var p := a.get_pixel(x, y)
			var q := b.get_pixel(x, y)
			total += maxf(maxf(absf(p.r - q.r), absf(p.g - q.g)), absf(p.b - q.b)) * 255.0
			count += 1
	return total / count


func gpu_milliseconds() -> float:
	var total := 0.0
	await frames(10)
	for i in 40:
		await process_frame
		total += RenderingServer.viewport_get_measured_render_time_gpu(viewport.get_viewport_rid())
	return total / 40.0


func _init() -> void:
	out_directory = argument("--out=", "")
	var size_text := argument("--size=", "1836x1140").split("x")
	size = Vector2i(int(size_text[0]), int(size_text[1]))
	card_count = int(argument("--cards=", "120"))
	tilt_degrees = float(argument("--tilt=", "0"))
	var only := argument("--only=", "")
	if not out_directory.is_empty():
		DirAccess.make_dir_recursive_absolute(out_directory)
	viewport = SubViewport.new()
	viewport.size = size
	viewport.own_world_3d = true
	viewport.render_target_update_mode = SubViewport.UPDATE_ALWAYS
	root.add_child(viewport)
	RenderingServer.viewport_set_measure_render_time(viewport.get_viewport_rid(), true)
	var environment := Environment.new()
	environment.background_mode = Environment.BG_COLOR
	environment.background_color = Color(0.45, 0.55, 0.7)
	environment.tonemap_mode = Environment.TONE_MAPPER_LINEAR
	camera = Camera3D.new()
	camera.environment = environment
	camera.fov = 40.0
	camera.near = 0.02
	camera.far = 20.0
	camera.position = Vector3(0, 0, 0.28)
	viewport.add_child(camera)
	var cards := Node3D.new()
	viewport.add_child(cards)
	build_cards(cards)
	camera.current = true
	await frames(5)
	print("BLOCKY renderer=%s size=%s cards=%d" % [RenderingServer.get_current_rendering_method(), size, card_count])

	# name, feature on, tile, slices, msaa, extra settings
	var settings := [
		["reference_tile1_512", true, 1, 512, 0, {}],
		["off_sorted", false, 6, 128, 0, {}],
		["tile6_128", true, 6, 128, 0, {}],
		["tile6_512", true, 6, 512, 0, {}],
		["tile4_128", true, 4, 128, 0, {}],
		["tile3_128", true, 3, 128, 0, {}],
		["tile2_128", true, 2, 128, 0, {}],
		["tile2_512", true, 2, 512, 0, {}],
		["tile1_128", true, 1, 128, 0, {}],
		["tile6_128_msaa4", true, 6, 128, 4, {}],
		["tile6_128_fixed_range", true, 6, 128, 0, {"rendering/oit/auto_range": false}],
		["tile6_128_margin_20cm", true, 6, 128, 0, {"rendering/oit/auto_range_margin": 0.2}],
	]
	var reference: Image
	for s in settings:
		if not only.is_empty() and s[0] != "reference_tile1_512" and not only.split(",").has(s[0]):
			continue
		ProjectSettings.set_setting("rendering/oit/auto_range", true)
		ProjectSettings.set_setting("rendering/oit/auto_range_margin", 0.02)
		ProjectSettings.set_setting("rendering/oit/enabled", s[1])
		ProjectSettings.set_setting("rendering/oit/tile_size", Vector2i(s[2], s[2]))
		ProjectSettings.set_setting("rendering/oit/slice_count", s[3])
		for key in s[5]:
			ProjectSettings.set_setting(key, s[5][key])
		viewport.msaa_3d = Viewport.MSAA_4X if s[4] == 4 else Viewport.MSAA_DISABLED
		await frames(12)
		var image := viewport.get_texture().get_image()
		if not out_directory.is_empty():
			image.save_png(out_directory.path_join(s[0] + ".png"))
			# A 6x enlargement of a 160 by 100 pixel patch, where single tiles can be seen.
			var patch := image.get_region(Rect2i(size.x / 2 - 80, size.y / 2 - 50, 160, 100))
			patch.resize(960, 600, Image.INTERPOLATE_NEAREST)
			patch.save_png(out_directory.path_join(s[0] + "_patch.png"))
		if s[0] == "reference_tile1_512":
			reference = image
		var time: float = await gpu_milliseconds()
		var memory := RenderingServer.get_rendering_info(RenderingServer.RENDERING_INFO_VIDEO_MEM_USED) / 1048576.0
		print("BLOCKY %-24s tile_edge_ratio(6)=%.2f (4)=%.2f (3)=%.2f (2)=%.2f  mean_difference_from_reference=%.1f/255  gpu=%.2f ms  video_memory=%.0f MiB" % [s[0], tile_edge_ratio(image, 6), tile_edge_ratio(image, 4), tile_edge_ratio(image, 3), tile_edge_ratio(image, 2), difference(image, reference), time, memory])
	quit(0)
