////////////////////////////////////////////////////////////////////////////////
// Copyright (c) 2014-2026, Andrew Cohen, Eric Wait, and Mark Winter
// All rights reserved.
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted under the terms of the BSD 3-Clause License.
// See the LICENSE file in the project root for full license text.
////////////////////////////////////////////////////////////////////////////////

// Python bindings (nanobind) for the viewer core: the _direct5d extension
// module behind the direct5d package.
//
// The module exposes one class, Viewer, which owns a ViewerContext that
// renders offscreen (a null native window handle). There is no window, no
// render thread and no event loop: every call runs to completion on the
// calling thread, with the GIL held, so the same script behaves identically
// on Direct3D 11, Metal and any later backend.
//
// Commands go through the same Message classes the MATLAB and standalone
// front ends use; each one is pushed to the viewer's queue and processed
// immediately. Anything the core reports as an error is raised as a Python
// RuntimeError.
//
// Data layout. Python volumes are C-contiguous uint8 arrays shaped
// (Z, Y, X), (C, Z, Y, X) or (T, C, Z, Y, X), so x varies fastest. The
// renderer's native layout is MATLAB's: y (the image row) varies fastest.
// Unless a volume was initialized with column_major=True, the bindings
// therefore transpose every slice on upload, which keeps the picture, the
// polygons and the physical sizes consistent with the other front ends.

#include <nanobind/nanobind.h>
#include <nanobind/ndarray.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/string.h>

#include "D3d/Camera.h"
#include "D3d/EigenHelpers.h"
#include "D3d/Renderer.h"
#include "D3d/VolumeInfo.h"
#include "Global/ViewerContext.h"
#include "Global/WidgetData.h"
#include "Messages/AnimMessages.h"
#include "Messages/LoadData.h"
#include "Messages/LoadMessages.h"
#include "Messages/QueuePolygon.h"
#include "Messages/ViewMessages.h"
#include "Rhi/IGpuDevice.h"

#include "stb_image_write.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace nb = nanobind;
using namespace nb::literals;

namespace
{
	const char* const nullBackendName = "Null";

	// The largest extent accepted for a viewport or a volume axis. The GPU
	// backends have tighter limits of their own and report them when hit.
	const int maxExtent = 16384;

	using ByteArray = nb::ndarray<const uint8_t, nb::c_contig, nb::device::cpu>;
	using ImageArray = nb::ndarray<nb::numpy, uint8_t, nb::shape<-1, -1, 4>, nb::c_contig>;

	//////////////////////////////////////////////////////////////////////////
	// Small helpers
	//////////////////////////////////////////////////////////////////////////

	std::string toLower(std::string text)
	{
		std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return text;
	}

	// Python strings arrive as UTF-8
	std::filesystem::path pathFromUtf8(const std::string& text)
	{
		return std::filesystem::path(std::u8string(text.begin(), text.end()));
	}

	// str, bytes or os.PathLike -> path
	std::filesystem::path pathFromPython(nb::handle value)
	{
		nb::object fsPath = nb::steal(PyOS_FSPath(value.ptr()));
		if ( !fsPath.is_valid() )
			throw nb::python_error();

		if ( PyBytes_Check(fsPath.ptr()) )
		{
			fsPath = nb::steal(PyUnicode_DecodeFSDefaultAndSize(PyBytes_AS_STRING(fsPath.ptr()), PyBytes_GET_SIZE(fsPath.ptr())));
			if ( !fsPath.is_valid() )
				throw nb::python_error();
		}

		return pathFromUtf8(nb::cast<std::string>(fsPath));
	}

	GraphicObjectTypes parseBuffer(const std::string& buffer)
	{
		const std::string name = toLower(buffer);
		if ( name == "original" )
			return GraphicObjectTypes::OriginalVolume;
		if ( name == "processed" )
			return GraphicObjectTypes::ProcessedVolume;

		throw nb::value_error(("unknown buffer '" + buffer + "': expected 'original' or 'processed'").c_str());
	}

	std::string shapeText(const std::vector<size_t>& shape)
	{
		std::string text = "(";
		for ( size_t i = 0; i < shape.size(); ++i )
		{
			if ( i > 0 )
				text += ", ";
			text += std::to_string(shape[i]);
		}
		if ( shape.size() == 1 )
			text += ",";
		return text + ")";
	}

	// The directory the renderer is given must CONTAIN a folder named Shaders.
	// Accept either that directory or the Shaders folder itself.
	std::string resolveShaderRoot(const std::filesystem::path& shaderDir)
	{
		std::error_code ec;
		if ( std::filesystem::is_directory(shaderDir / "Shaders", ec) )
			return shaderDir.string();

		if ( std::filesystem::is_directory(shaderDir, ec) )
		{
			std::filesystem::path full = std::filesystem::absolute(shaderDir, ec).lexically_normal();
			if ( !full.has_filename() )
				full = full.parent_path();

			// On a case-sensitive file system the folder really has to be
			// spelled "Shaders": that is the name the renderer opens.
			if ( toLower(full.filename().string()) == "shaders" && std::filesystem::is_directory(full.parent_path() / "Shaders", ec) )
				return full.parent_path().string();
		}

		throw nb::value_error(("shader_dir '" + shaderDir.string() + "' is neither a folder named 'Shaders' holding the shader sources "
			"nor a directory that contains one").c_str());
	}

	// Swaps the two in-plane axes of every slice: a (rows of sizeFast) slice
	// becomes a (rows of sizeSlow) one. Blocked so both sides stay in cache.
	void transposeSlices(const uint8_t* src, uint8_t* dst, size_t sizeFast, size_t sizeSlow, size_t numSlices)
	{
		const size_t block = 64;
		const size_t sliceSize = sizeFast * sizeSlow;

		for ( size_t s = 0; s < numSlices; ++s )
		{
			const uint8_t* in = src + s * sliceSize;
			uint8_t* out = dst + s * sliceSize;

			for ( size_t f0 = 0; f0 < sizeFast; f0 += block )
			{
				const size_t f1 = std::min(f0 + block, sizeFast);
				for ( size_t w0 = 0; w0 < sizeSlow; w0 += block )
				{
					const size_t w1 = std::min(w0 + block, sizeSlow);
					for ( size_t f = f0; f < f1; ++f )
					{
						uint8_t* outRow = out + f * sizeSlow;
						for ( size_t w = w0; w < w1; ++w )
							outRow[w] = in[f + w * sizeFast];
					}
				}
			}
		}
	}

	//////////////////////////////////////////////////////////////////////////
	// Reading numeric tables (polygon data, matrices) from Python
	//////////////////////////////////////////////////////////////////////////

	struct NumberTable
	{
		std::vector<double> values;		// row-major
		size_t rows = 0;
		size_t cols = 0;				// 0 when the input was a flat list
	};

	template <typename T>
	void copyNumbers(const void* data, size_t count, std::vector<double>& out)
	{
		const T* typed = static_cast<const T*>(data);
		out.resize(count);
		for ( size_t i = 0; i < count; ++i )
			out[i] = static_cast<double>(typed[i]);
	}

	// Any C-contiguous 1-D or 2-D numeric buffer (NumPy array, array.array,
	// memoryview, ...). Returns false if value is not such a buffer.
	bool readNumberBuffer(nb::handle value, NumberTable& table, const char* name)
	{
		nb::ndarray<nb::ro, nb::c_contig, nb::device::cpu> arr;
		if ( !nb::try_cast(value, arr, false) )
			return false;

		if ( arr.ndim() != 1 && arr.ndim() != 2 )
			throw nb::value_error((std::string(name) + " must be a 1-D or 2-D array").c_str());

		const size_t count = arr.size();
		table.rows = arr.shape(0);
		table.cols = (arr.ndim() == 2) ? arr.shape(1) : 0;

		const nb::dlpack::dtype dt = arr.dtype();
		if ( dt == nb::dtype<double>() )			copyNumbers<double>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<float>() )		copyNumbers<float>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<int64_t>() )		copyNumbers<int64_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<uint64_t>() )		copyNumbers<uint64_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<int32_t>() )		copyNumbers<int32_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<uint32_t>() )		copyNumbers<uint32_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<int16_t>() )		copyNumbers<int16_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<uint16_t>() )		copyNumbers<uint16_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<int8_t>() )		copyNumbers<int8_t>(arr.data(), count, table.values);
		else if ( dt == nb::dtype<uint8_t>() )		copyNumbers<uint8_t>(arr.data(), count, table.values);
		else
			throw nb::type_error((std::string(name) + " has an unsupported element type (expected integers or floats)").c_str());

		return true;
	}

	double numberFromPython(PyObject* item, const char* name)
	{
		const double value = PyFloat_AsDouble(item);
		if ( value == -1.0 && PyErr_Occurred() )
		{
			PyErr_Clear();
			throw nb::type_error((std::string(name) + " must contain only numbers").c_str());
		}
		return value;
	}

	// A flat sequence of numbers, or a sequence of equally long sequences
	NumberTable readNumberTable(nb::handle value, const char* name)
	{
		NumberTable table;
		if ( readNumberBuffer(value, table, name) )
			return table;

		if ( PyUnicode_Check(value.ptr()) || PyBytes_Check(value.ptr()) )
			throw nb::type_error((std::string(name) + " must be a sequence of numbers").c_str());

		nb::object outer = nb::steal(PySequence_Fast(value.ptr(), ""));
		if ( !outer.is_valid() )
		{
			PyErr_Clear();
			throw nb::type_error((std::string(name) + " must be an array or a sequence of numbers").c_str());
		}

		const Py_ssize_t numOuter = PySequence_Fast_GET_SIZE(outer.ptr());
		table.rows = static_cast<size_t>(numOuter);

		for ( Py_ssize_t i = 0; i < numOuter; ++i )
		{
			PyObject* item = PySequence_Fast_GET_ITEM(outer.ptr(), i);

			// Arrays are sequences that also pass for numbers; plain floats and
			// integers (and NumPy scalars) are not sequences
			const bool nested = PySequence_Check(item) && !PyFloat_Check(item) && !PyLong_Check(item);
			if ( i == 0 && nested )
				table.cols = 1;		// replaced by the first row's length below

			if ( nested != (table.cols != 0) )
				throw nb::value_error((std::string(name) + " mixes numbers and nested sequences").c_str());

			if ( !nested )
			{
				table.values.push_back(numberFromPython(item, name));
				continue;
			}

			nb::object inner = nb::steal(PySequence_Fast(item, ""));
			if ( !inner.is_valid() || PyUnicode_Check(item) )
			{
				PyErr_Clear();
				throw nb::type_error((std::string(name) + " must contain only numbers").c_str());
			}

			const size_t numInner = static_cast<size_t>(PySequence_Fast_GET_SIZE(inner.ptr()));
			if ( i == 0 )
				table.cols = numInner;

			if ( numInner != table.cols || numInner == 0 )
				throw nb::value_error((std::string(name) + " has rows of different (or zero) length").c_str());

			for ( size_t j = 0; j < numInner; ++j )
				table.values.push_back(numberFromPython(PySequence_Fast_GET_ITEM(inner.ptr(), static_cast<Py_ssize_t>(j)), name));
		}

		return table;
	}

	// An (N, 3) table, or a flat list of 3*N numbers. Returns N.
	size_t readTriples(nb::handle value, const char* name, std::vector<double>& rowMajor)
	{
		NumberTable table = readNumberTable(value, name);

		const bool shaped = (table.cols == 3);
		const bool flat = (table.cols == 0 && table.values.size() % 3 == 0);
		if ( (!shaped && !flat) || table.values.empty() )
			throw nb::value_error((std::string(name) + " must be a non-empty (N, 3) array or a flat sequence of 3*N numbers").c_str());

		rowMajor = std::move(table.values);
		return rowMajor.size() / 3;
	}

	// QueuePolygon wants MATLAB's layout: all first components, then all
	// second ones, then all third ones.
	std::vector<double> toColumnLayout(const std::vector<double>& rowMajor, size_t count, double offset)
	{
		std::vector<double> columns(rowMajor.size());
		for ( size_t i = 0; i < count; ++i )
		{
			for ( size_t j = 0; j < 3; ++j )
				columns[i + j * count] = rowMajor[3 * i + j] + offset;
		}
		return columns;
	}

	void appendToFile(void* context, void* data, int size)
	{
		std::ofstream* file = static_cast<std::ofstream*>(context);
		file->write(static_cast<const char*>(data), size);
	}

	//////////////////////////////////////////////////////////////////////////
	// The viewer
	//////////////////////////////////////////////////////////////////////////

	class PyViewer
	{
	public:
		PyViewer(int widthIn, int heightIn, const std::filesystem::path& shaderDir, int dpiScaleIn)
			: width(widthIn), height(heightIn), dpiScale(dpiScaleIn)
		{
			checkViewport(width, height, dpiScale);

			// Find out what this platform renders with before committing to it
			std::unique_ptr<IGpuDevice> device = createDefaultGpuDevice();
			if ( !device )
			{
				backendName = nullBackendName;
				return;
			}

			backendName = device->backendName();

			// The placeholder backend cannot draw: stay closed rather than fail,
			// so that scripts can test for it (see is_open)
			if ( backendName == nullBackendName )
				return;

			const std::string shaderRoot = resolveShaderRoot(shaderDir);

			ctx = std::make_unique<ViewerContext>();

			std::string failure;
			try
			{
				// A null window handle: everything renders offscreen
				const long result = ctx->initRenderResources(shaderRoot, Vec<int>(width, height, 1), nullptr, std::move(device));
				if ( result < 0 )
					failure = "the " + backendName + " renderer could not be initialized";
			}
			catch ( const std::exception& e )
			{
				failure = e.what();
			}

			if ( failure.empty() )
			{
				attachWidget(*ctx, arrowFaces, numArrowFaces/3, arrowVerts, numArrowVerts/3, arrowNorms, numArrowNorms/3,
					sphereFaces, numSphereFaces/3, sphereVerts, numSphereVerts/3, sphereNorms, numSphereNorms/3);

				ctx->msgQueueToDirectX.open();
				ctx->rendererInit = true;

				if ( dpiScale != 100 )
					applyViewport();
			}

			const std::string errors = drainErrors();
			if ( !failure.empty() || !errors.empty() )
			{
				close();

				std::string message = failure.empty() ? "the viewer reported errors while starting" : failure;
				if ( !errors.empty() )
					message += ": " + errors;
				throw std::runtime_error(message + " (shader root: " + shaderRoot + ")");
			}
		}

		~PyViewer()
		{
			close();
		}

		PyViewer(const PyViewer&) = delete;
		PyViewer& operator=(const PyViewer&) = delete;

		void close()
		{
			if ( !ctx )
				return;

			ctx->msgQueueToDirectX.close();
			ctx->shutdownRenderResources();
			ctx.reset();

			hasVolume = false;
		}

		// Properties ///////////////////////////////////////////////////////////

		const std::string& getBackendName() const { return backendName; }
		bool isOpen() const { return ctx != nullptr && ctx->renderer != nullptr; }

		int getNumFrames() const
		{
			return isOpen() ? static_cast<int>(ctx->renderer->getNumberOfFrames()) : 0;
		}

		std::pair<int, int> getViewportSize() const { return {width, height}; }

		std::pair<int, int> getCaptureSize() const
		{
			return {(width * 100) / dpiScale, (height * 100) / dpiScale};
		}

		// Volumes //////////////////////////////////////////////////////////////

		void initVolume(const std::array<int, 3>& dims, const std::array<float, 3>& voxelSize, int numChannels, int numFrames, bool columnMajorIn)
		{
			requireOpen();

			for ( int d : dims )
			{
				if ( d < 1 || d > maxExtent )
					throw nb::value_error("dims must be three positive sizes (x, y, z)");
			}
			for ( float s : voxelSize )
			{
				if ( !(s > 0.0f) || !std::isfinite(s) )
					throw nb::value_error("phys_size must be three positive voxel sizes (px, py, pz)");
			}
			if ( numChannels < 1 )
				throw nb::value_error("num_channels must be at least 1");
			if ( numFrames < 1 )
				throw nb::value_error("num_frames must be at least 1");

			// The renderer's own axis order is (rows, columns, slices) = (y, x, z),
			// for the voxel counts and the physical extents alike
			const Vec<size_t> engineDims(static_cast<size_t>(dims[1]), static_cast<size_t>(dims[0]), static_cast<size_t>(dims[2]));
			const Vec<float> engineSize(dims[1] * voxelSize[1], dims[0] * voxelSize[0], dims[2] * voxelSize[2]);

			hasVolume = false;
			send("init_volume", new MessageInitVolume(numFrames, numChannels, engineDims, engineSize, true));

			volX = static_cast<size_t>(dims[0]);
			volY = static_cast<size_t>(dims[1]);
			volZ = static_cast<size_t>(dims[2]);
			volChannels = numChannels;
			volFrames = numFrames;
			columnMajor = columnMajorIn;
			hasVolume = true;
		}

		void loadVolume(const ByteArray& data, const std::string& buffer)
		{
			requireVolume();
			const GraphicObjectTypes type = parseBuffer(buffer);

			checkVolumeShape(data, true);

			const size_t numVolumes = static_cast<size_t>(volChannels) * static_cast<size_t>(volFrames);
			const unsigned char* voxels = toEngineLayout(data.data(), numVolumes);

			upload("load_volume", new MessageLoadTexture(type, const_cast<unsigned char*>(voxels)));
		}

		void loadFrame(const ByteArray& data, int frame, const std::string& buffer)
		{
			requireVolume();
			const GraphicObjectTypes type = parseBuffer(buffer);

			if ( frame < 0 || frame >= volFrames )
				throw nb::index_error(("frame " + std::to_string(frame) + " is out of range for a volume with "
					+ std::to_string(volFrames) + " frame(s)").c_str());

			checkVolumeShape(data, false);

			const unsigned char* voxels = toEngineLayout(data.data(), static_cast<size_t>(volChannels));

			upload("load_frame", new MessageLoadTextureFrame(type, frame, const_cast<unsigned char*>(voxels)));
		}

		void setTransferFunction(int channel, float a, float b, float c, float minVal, float maxVal,
			const std::array<float, 3>& color, float alpha, const std::string& buffer)
		{
			requireVolume();
			const GraphicObjectTypes type = parseBuffer(buffer);

			if ( channel < 0 || channel >= volChannels )
				throw nb::index_error(("channel " + std::to_string(channel) + " is out of range for a volume with "
					+ std::to_string(volChannels) + " channel(s)").c_str());

			MessageUpdateTransferFcn* msg = new MessageUpdateTransferFcn(type, channel);
			msg->setTransferFcn(Vec<float>(a, b, c));
			msg->setRange(Vec<float>(minVal, maxVal, 1.0f));
			msg->setColor(Vec<float>(color[0], color[1], color[2]), alpha);

			send("set_transfer_function", msg);
		}

		void setLighting(bool on, const std::string& buffer)
		{
			requireVolume();
			send("set_lighting", new MessageSetTextureLighting(parseBuffer(buffer), on));
		}

		void setAttenuation(bool on, const std::string& buffer)
		{
			requireVolume();
			send("set_attenuation", new MessageSetTextureAttenuation(parseBuffer(buffer), on));
		}

		void setFrame(int frame)
		{
			requireOpen();

			const int numFrames = getNumFrames();
			if ( frame < 0 || frame >= std::max(numFrames, 1) )
				throw nb::index_error(("frame " + std::to_string(frame) + " is out of range for " + std::to_string(numFrames) + " frame(s)").c_str());

			send("set_frame", new MessageSetMovieFrame(frame));
		}

		// View /////////////////////////////////////////////////////////////////

		void setCamera(const std::array<float, 3>& eye, const std::array<float, 3>& look, const std::array<float, 3>& up)
		{
			requireOpen();

			const Eigen::Vector3f eyeV(eye[0], eye[1], eye[2]);
			const Eigen::Vector3f lookV(look[0], look[1], look[2]);
			const Eigen::Vector3f upV(up[0], up[1], up[2]);

			const Eigen::Vector3f forward = lookV - eyeV;
			if ( !(forward.norm() > 0.0f) || !(forward.cross(upV).norm() > 0.0f) || !eyeV.allFinite() || !lookV.allFinite() || !upV.allFinite() )
				throw nb::value_error("eye and look must differ, and up must not be parallel to the viewing direction");

			ctx->cameraDefaultMesh->setCamera(Vec<float>(eye[0], eye[1], eye[2]), Vec<float>(look[0], look[1], look[2]), Vec<float>(up[0], up[1], up[2]));
			ctx->renderer->forceUpdate();
		}

		void resetView()
		{
			requireOpen();
			send("reset_view", new MessageResetView());
		}

		void setWorldRotation(nb::handle matrix)
		{
			requireOpen();

			const NumberTable table = readNumberTable(matrix, "matrix");

			size_t order = 0;
			if ( table.values.size() == 16 && (table.cols == 4 || table.cols == 0) )
				order = 4;
			else if ( table.values.size() == 9 && (table.cols == 3 || table.cols == 0) )
				order = 3;
			else
				throw nb::value_error("matrix must be 4x4 or 3x3 (nested or as a flat row-major sequence of 16 or 9 numbers)");

			Eigen::Matrix4f rotation = Eigen::Matrix4f::Identity();
			for ( size_t r = 0; r < order; ++r )
			{
				for ( size_t c = 0; c < order; ++c )
				{
					const double value = table.values[order * r + c];
					if ( !std::isfinite(value) )
						throw nb::value_error("matrix must contain only finite numbers");

					rotation(static_cast<Eigen::Index>(r), static_cast<Eigen::Index>(c)) = static_cast<float>(value);
				}
			}

			ctx->renderer->setWorldRotation(rotation);
			ctx->renderer->forceUpdate();
		}

		std::array<std::array<float, 4>, 4> getWorldRotation()
		{
			requireOpen();

			const Eigen::Matrix4f rotation = ctx->renderer->getRootWorldRotation();

			std::array<std::array<float, 4>, 4> rows{};
			for ( int r = 0; r < 4; ++r )
			{
				for ( int c = 0; c < 4; ++c )
					rows[r][c] = rotation(r, c);
			}
			return rows;
		}

		void rotateWorld(float rx, float ry, float rz)
		{
			requireOpen();

			const Eigen::Matrix4f applied = rotationZ(rz) * rotationY(ry) * rotationX(rx);
			ctx->renderer->setWorldRotation(applied * ctx->renderer->getRootWorldRotation());
			ctx->renderer->forceUpdate();
		}

		void setClipPlanes(float front, float back)
		{
			requireOpen();

			ctx->renderer->FrontClipPos(front);
			ctx->renderer->BackClipPos(back);
			ctx->renderer->forceUpdate();
		}

		void setBackgroundColor(float r, float g, float b)
		{
			requireOpen();
			send("set_background_color", new MessageSetBackgroundColor(Vec<float>(r, g, b)));
		}

		void setViewportSize(int widthIn, int heightIn)
		{
			requireOpen();
			checkViewport(widthIn, heightIn, dpiScale);

			width = widthIn;
			height = heightIn;
			applyViewport();
			raiseOnErrors(true, "set_viewport_size");
		}

		void setDpiScale(int scale)
		{
			requireOpen();
			checkViewport(width, height, scale);

			dpiScale = scale;
			applyViewport();
			raiseOnErrors(true, "set_dpi_scale");
		}

		int getDpiScale() const { return dpiScale; }

		// Polygons /////////////////////////////////////////////////////////////

		void addPolygon(int index, int frame, nb::handle faces, nb::handle verts, nb::handle normals,
			const std::array<double, 3>& color, const std::string& label)
		{
			requireVolume();

			if ( frame < 0 || frame >= volFrames )
				throw nb::index_error(("frame " + std::to_string(frame) + " is out of range for a volume with "
					+ std::to_string(volFrames) + " frame(s)").c_str());

			std::vector<double> faceRows, vertRows, normalRows;
			const size_t numFaces = readTriples(faces, "faces", faceRows);
			const size_t numVerts = readTriples(verts, "verts", vertRows);
			const size_t numNormals = readTriples(normals, "normals", normalRows);

			if ( numNormals != numVerts )
				throw nb::value_error("normals must have one row per vertex");

			for ( double vertexIndex : faceRows )
			{
				if ( !(vertexIndex >= 0.0) || vertexIndex >= static_cast<double>(numVerts) || vertexIndex != std::floor(vertexIndex) )
					throw nb::index_error("faces must hold zero-based vertex indices smaller than the number of vertices");
			}

			for ( const std::vector<double>* rows : {&vertRows, &normalRows} )
			{
				for ( double value : *rows )
				{
					if ( !std::isfinite(value) )
						throw nb::value_error("verts and normals must contain only finite numbers");
				}
			}

			if ( ctx->renderer->findSceneObject(GraphicObjectTypes::Polygons, index) != nullptr )
				throw nb::value_error(("a polygon with index " + std::to_string(index) + " already exists").c_str());

			// Zero-based faces and voxel coordinates become MATLAB's one-based ones
			const std::vector<double> faceData = toColumnLayout(faceRows, numFaces, 1.0);
			const std::vector<double> vertData = toColumnLayout(vertRows, numVerts, 1.0);
			const std::vector<double> normData = toColumnLayout(normalRows, numVerts, 0.0);
			std::array<double, 3> colorData = color;

			// QueuePolygon copies everything it is given
			QueuePolygon* polygon = new QueuePolygon(numFaces, numVerts, numNormals, frame, index, label);
			polygon->setfaceData(const_cast<double*>(faceData.data()));
			polygon->setvertData(const_cast<double*>(vertData.data()));
			polygon->setnormData(const_cast<double*>(normData.data()));
			polygon->setcolorData(colorData.data());

			MessageLoadPolys* msg = new MessageLoadPolys(1);
			msg->addPoly(polygon);

			send("add_polygon", msg);
		}

		void deleteAllPolygons()
		{
			requireOpen();
			send("delete_all_polygons", new MessageDeleteAllPolys());
		}

		void setPolygonWireframe(bool on)
		{
			requireOpen();
			send("set_polygon_wireframe", new MessageSetPolyWireframe(on));
		}

		void setPolygonLighting(bool on)
		{
			requireOpen();
			send("set_polygon_lighting", new MessageSetPolyLighting(on));
		}

		// Overlays /////////////////////////////////////////////////////////////

		void showLabels(bool on)		{ requireOpen(); send("show_labels", new MessageShowLabels(on)); }
		void showScaleBar(bool on)		{ requireOpen(); send("show_scale_bar", new MessageShowScale(on)); }
		void showFrameNumber(bool on)	{ requireOpen(); send("show_frame_number", new MessageShowFrame(on)); }
		void showWidget(bool on)		{ requireOpen(); send("show_widget", new MessageShowObjectType(GraphicObjectTypes::Widget, on)); }

		// Rendering ////////////////////////////////////////////////////////////

		// Draws one frame and waits for it: reading the target back cannot
		// return before the GPU has finished every draw call of the frame.
		void render()
		{
			Vec<size_t> dims(0, 0, 0);
			captureFrame(dims, false);
		}

		ImageArray capture()
		{
			requireOpen();

			// Returning a NumPy array needs NumPy; say so before doing the work
			try
			{
				nb::module_::import_("numpy");
			}
			catch ( nb::python_error& )
			{
				throw nb::import_error("capture() returns a NumPy array, but NumPy is not installed; use capture_bytes() instead");
			}

			Vec<size_t> dims(0, 0, 0);
			std::unique_ptr<unsigned char[]> pixels = captureFrame(dims, true);

			// The array owns the pixels through the capsule
			unsigned char* raw = pixels.release();
			nb::capsule owner(raw, [](void* p) noexcept { delete[] static_cast<unsigned char*>(p); });

			return ImageArray(raw, {dims.y, dims.x, size_t(4)}, owner);
		}

		nb::bytes captureBytes()
		{
			Vec<size_t> dims(0, 0, 0);
			std::unique_ptr<unsigned char[]> pixels = captureFrame(dims, true);

			return nb::bytes(reinterpret_cast<const char*>(pixels.get()), dims.x * dims.y * 4);
		}

		void savePng(nb::handle pathIn)
		{
			requireOpen();
			const std::filesystem::path path = pathFromPython(pathIn);

			Vec<size_t> dims(0, 0, 0);
			std::unique_ptr<unsigned char[]> pixels = captureFrame(dims, true);

			// Through a stream so that non-ASCII paths work on every platform
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if ( !file )
				throw nb::value_error(("unable to open '" + path.string() + "' for writing").c_str());

			const int written = stbi_write_png_to_func(appendToFile, &file, static_cast<int>(dims.x), static_cast<int>(dims.y), 4,
				pixels.get(), static_cast<int>(dims.x * 4));
			file.close();

			if ( written == 0 || !file )
				throw std::runtime_error("failed to write the PNG file '" + path.string() + "'");
		}

	private:
		static void checkViewport(int widthIn, int heightIn, int scale)
		{
			if ( widthIn < 1 || heightIn < 1 || widthIn > maxExtent || heightIn > maxExtent )
				throw nb::value_error("the viewport width and height must be between 1 and 16384");
			if ( scale < 1 || scale > 1000 )
				throw nb::value_error("dpi_scale is a percentage between 1 and 1000 (100 renders at the viewport size)");
			if ( (widthIn * 100) / scale < 1 || (heightIn * 100) / scale < 1 )
				throw nb::value_error("dpi_scale leaves no pixels to render at this viewport size");
		}

		void requireOpen() const
		{
			if ( isOpen() )
				return;

			if ( backendName == nullBackendName )
				throw std::runtime_error("this platform has no GPU backend yet (backend_name is 'Null'), so the viewer cannot render");

			throw std::runtime_error("the viewer is closed");
		}

		void requireVolume() const
		{
			requireOpen();
			if ( !hasVolume )
				throw std::runtime_error("no volume has been initialized: call init_volume() first");
		}

		// Everything the core reported since the last call, errors joined together
		std::string drainErrors()
		{
			std::string errors;
			if ( !ctx || ctx->msgQueueToMex.isempty() )
				return errors;

			for ( const RtnMessage& msg : ctx->msgQueueToMex.flushQueue() )
			{
				if ( msg.command != "error" )
					continue;

				if ( !errors.empty() )
					errors += "; ";
				errors += msg.message;
			}

			return errors;
		}

		void raiseOnErrors(bool succeeded, const char* what)
		{
			const std::string errors = drainErrors();
			if ( succeeded && errors.empty() )
				return;

			std::string message = std::string(what) + " failed";
			if ( !errors.empty() )
				message += ": " + errors;
			throw std::runtime_error(message);
		}

		// Queues a command and runs it (and anything else pending) right away.
		// Takes ownership of msg.
		void send(const char* what, Message* msg)
		{
			MessageQueue& queue = ctx->msgQueueToDirectX;
			queue.pushMessage(msg);

			bool succeeded = true;
			while ( queue.getNumMessages() > 0 )
				succeeded = queue.processNext(*ctx) && succeeded;

			ctx->renderer->forceUpdate();
			raiseOnErrors(succeeded, what);
		}

		// send() for a texture upload: the transposed copy, if one was made, is
		// only needed until the textures exist
		void upload(const char* what, Message* msg)
		{
			try
			{
				send(what, msg);
			}
			catch ( ... )
			{
				releaseScratch();
				throw;
			}

			releaseScratch();
		}

		// Both target chains follow the viewport, so a frame looks the same
		// whichever one it is drawn into
		void applyViewport()
		{
			const Vec<int> size(width, height, 1);
			for ( TargetChains chain : {TargetChains::Screen, TargetChains::Capture} )
				ctx->renderer->setDpiScale(dpiScale, chain);		// resizes the chain as well

			for ( TargetChains chain : {TargetChains::Screen, TargetChains::Capture} )
				ctx->renderer->resizeViewPort(size, chain);

			ctx->renderer->forceUpdate();
		}

		// Renders the offscreen chain and reads it back as tightly packed RGBA rows
		std::unique_ptr<unsigned char[]> captureFrame(Vec<size_t>& dims, bool opaque)
		{
			requireOpen();

			std::unique_ptr<unsigned char[]> pixels(ctx->renderer->captureWindow(dims));
			raiseOnErrors(pixels != nullptr, "rendering");

			if ( dims.x == 0 || dims.y == 0 )
				throw std::runtime_error("rendering produced an empty frame");

			// The blended volume leaves a meaningless alpha behind; captured
			// frames are opaque, as the renderer's own PNG capture makes them
			if ( opaque )
			{
				const size_t numPixels = dims.x * dims.y;
				for ( size_t i = 0; i < numPixels; ++i )
					pixels[4 * i + 3] = 255;
			}

			return pixels;
		}

		// data must be flat, or hold the volume in one of the documented shapes
		void checkVolumeShape(const ByteArray& data, bool wholeMovie) const
		{
			// One volume, as its axes are laid out in memory (slowest first)
			const std::vector<size_t> volumeShape = columnMajor
				? std::vector<size_t>{volZ, volX, volY}
				: std::vector<size_t>{volZ, volY, volX};

			std::vector<size_t> fullShape;
			if ( wholeMovie )
				fullShape.push_back(static_cast<size_t>(volFrames));
			fullShape.push_back(static_cast<size_t>(volChannels));
			fullShape.insert(fullShape.end(), volumeShape.begin(), volumeShape.end());

			size_t expectedSize = 1;
			for ( size_t extent : fullShape )
				expectedSize *= extent;

			std::vector<size_t> shape(data.ndim());
			for ( size_t i = 0; i < data.ndim(); ++i )
				shape[i] = data.shape(i);

			// Leading axes of length one may be left out: (Z, Y, X) for a single
			// channel, (C, Z, Y, X) for a single frame
			bool matches = false;
			for ( size_t skip = 0; skip + 3 <= fullShape.size() && !matches; ++skip )
			{
				if ( skip > 0 && fullShape[skip - 1] != 1 )
					break;

				matches = (shape == std::vector<size_t>(fullShape.begin() + static_cast<std::ptrdiff_t>(skip), fullShape.end()));
			}

			// A flat buffer (bytes, bytearray, memoryview, 1-D array) of the right length
			if ( !matches && shape.size() == 1 && shape[0] == expectedSize )
				matches = true;

			if ( matches )
				return;

			const std::string axes = std::string(wholeMovie ? "(T, C, " : "(C, ") + (columnMajor ? "Z, X, Y)" : "Z, Y, X)");
			throw nb::value_error(("data has shape " + shapeText(shape) + " but init_volume() set up " + shapeText(fullShape) + " as " + axes
				+ " (leading axes of length 1 may be dropped, or pass a flat buffer of " + std::to_string(expectedSize) + " bytes)").c_str());
		}

		// The voxels in the renderer's native layout: the caller's own buffer if
		// it already is column-major, otherwise a transposed copy in scratch
		const unsigned char* toEngineLayout(const uint8_t* voxels, size_t numVolumes)
		{
			if ( columnMajor )
				return voxels;

			scratch.resize(numVolumes * volX * volY * volZ);
			transposeSlices(voxels, scratch.data(), volX, volY, numVolumes * volZ);

			return scratch.data();
		}

		void releaseScratch()
		{
			std::vector<uint8_t>().swap(scratch);
		}

		std::unique_ptr<ViewerContext> ctx;
		std::string backendName;

		int width;
		int height;
		int dpiScale;

		// The volume set up by init_volume, in the Python-facing (x, y, z) order
		bool hasVolume = false;
		bool columnMajor = false;
		size_t volX = 0;
		size_t volY = 0;
		size_t volZ = 0;
		int volChannels = 0;
		int volFrames = 0;

		std::vector<uint8_t> scratch;
	};

	// Without an explicit shader_dir, use the Shaders folder beside this module
	std::filesystem::path defaultShaderDir()
	{
		nb::object moduleName = nb::type<PyViewer>().attr("__module__");
		nb::object module = nb::module_::import_("sys").attr("modules")[moduleName];

		return pathFromPython(module.attr("__file__")).parent_path() / "Shaders";
	}

	std::string defaultBackendName()
	{
		std::unique_ptr<IGpuDevice> device = createDefaultGpuDevice();
		return device ? std::string(device->backendName()) : std::string(nullBackendName);
	}
}

NB_MODULE(_direct5d, m)
{
	m.doc() = "Offscreen 5-D (x, y, z, channel, time) volume renderer: nanobind bindings for the Direct 5D Viewer core.";

	m.def("default_backend_name", &defaultBackendName,
		"Name of the GPU backend this build renders with ('DirectX 11', 'Metal', ...),\n"
		"or 'Null' where there is none yet. Does not touch the GPU.");

	nb::class_<PyViewer>(m, "Viewer",
		"An offscreen volume viewer.\n\n"
		"There is no window and no event loop: every method runs to completion on the\n"
		"calling thread, and frames are rendered into an offscreen target that\n"
		"capture(), capture_bytes() and save_png() read back. Use one viewer from one\n"
		"thread at a time.\n\n"
		"Volumes are 8-bit. A volume is described once with init_volume() and then\n"
		"filled with load_volume() or load_frame(). Arrays are C-contiguous uint8,\n"
		"shaped (T, C, Z, Y, X), (C, Z, Y, X) or (Z, Y, X): x varies fastest. Any\n"
		"object with the buffer protocol works (NumPy is optional), and a flat\n"
		"bytes/bytearray of the same total length is accepted as well.\n\n"
		"On a platform without a GPU backend the viewer is created closed:\n"
		"backend_name is 'Null', is_open is False and everything else raises.")

		.def("__init__", [](PyViewer* self, int width, int height, nb::handle shaderDir, int dpiScale)
			{
				std::filesystem::path dir;
				if ( shaderDir.is_valid() && !shaderDir.is_none() )
					dir = pathFromPython(shaderDir);

				if ( dir.empty() )
					dir = defaultShaderDir();

				new (self) PyViewer(width, height, dir, dpiScale);
			},
			"width"_a = 1280, "height"_a = 720, "shader_dir"_a = "", "dpi_scale"_a = 100,
			nb::sig("def __init__(self, width: int = 1280, height: int = 720, shader_dir: str | os.PathLike = '', dpi_scale: int = 100) -> None"),
			"Create an offscreen viewer.\n\n"
			"width, height -- viewport size in pixels.\n"
			"shader_dir -- the folder named 'Shaders' that holds the shader sources (or the\n"
			"    directory containing it). Empty selects the one beside this module.\n"
			"dpi_scale -- percentage by which the rendered frame is reduced: 100 renders\n"
			"    width x height pixels, 200 renders (width/2) x (height/2).")

		.def_prop_ro("backend_name", &PyViewer::getBackendName,
			"Name of the GPU backend: 'DirectX 11', 'Metal', ... or 'Null' when there is none.")
		.def_prop_ro("is_open", &PyViewer::isOpen,
			"True while the viewer has a renderer (until close(), and never on the 'Null' backend).")
		.def_prop_ro("num_frames", &PyViewer::getNumFrames,
			"Number of time frames of the current volume (0 when closed).")
		.def_prop_ro("viewport_size", &PyViewer::getViewportSize,
			"The viewport as (width, height) in pixels, before dpi_scale is applied.")
		.def_prop_ro("capture_size", &PyViewer::getCaptureSize,
			"Size (width, height) of the frames capture() returns: viewport_size reduced by dpi_scale.")
		.def_prop_ro("dpi_scale", &PyViewer::getDpiScale,
			"The current DPI scale percentage (see set_dpi_scale).")

		.def("init_volume", &PyViewer::initVolume,
			"dims"_a, "phys_size"_a = std::array<float, 3>{1.0f, 1.0f, 1.0f}, "num_channels"_a = 1, "num_frames"_a = 1, "column_major"_a = false,
			"Describe the volume that load_volume() / load_frame() will fill. Discards any\n"
			"volume and polygons loaded before.\n\n"
			"dims -- (x, y, z) voxel counts = (width, height, depth).\n"
			"phys_size -- (px, py, pz) physical size of ONE voxel along x, y and z, in any\n"
			"    unit (e.g. microns). Only the proportions affect the picture; the extent\n"
			"    of the volume is dims * phys_size.\n"
			"num_channels, num_frames -- channels per frame and time frames.\n"
			"column_major -- memory layout of the arrays given to the loaders:\n"
			"    False (default): C-order arrays shaped (T, C, Z, Y, X) / (C, Z, Y, X) /\n"
			"        (Z, Y, X), x fastest. Each slice is transposed into the renderer's\n"
			"        layout on upload (one temporary copy).\n"
			"    True: the renderer's native, MATLAB-style layout with y fastest, i.e. a\n"
			"        C-order array shaped (T, C, Z, X, Y) / (C, Z, X, Y) / (Z, X, Y), or\n"
			"        equivalently a Fortran-order (Y, X, Z, C, T) array. Uploaded as is.\n"
			"    dims and phys_size are (x, y, z) either way.")

		.def("load_volume", &PyViewer::loadVolume, "data"_a.noconvert(), "buffer"_a = "original",
			"Upload every frame and channel of the volume, synchronously.\n\n"
			"data -- C-contiguous uint8, shaped (T, C, Z, Y, X); (C, Z, Y, X) when there is\n"
			"    one frame; (Z, Y, X) when there is also one channel (see init_volume for\n"
			"    column_major). A flat buffer of exactly T*C*Z*Y*X bytes in the same order\n"
			"    is accepted too. The size must match init_volume().\n"
			"buffer -- 'original' or 'processed'. The loaded buffer becomes the visible one.")

		.def("load_volume_bytes", &PyViewer::loadVolume, "data"_a.noconvert(), "buffer"_a = "original",
			"load_volume() for a flat bytes-like object (bytes, bytearray, memoryview):\n"
			"T*C*Z*Y*X bytes ordered as a C-order (T, C, Z, Y, X) array. Needs no NumPy.")

		.def("load_frame", &PyViewer::loadFrame, "data"_a.noconvert(), "frame"_a = 0, "buffer"_a = "original",
			"Upload all channels of one time frame, synchronously.\n\n"
			"data -- C-contiguous uint8, shaped (C, Z, Y, X); (Z, Y, X) when there is one\n"
			"    channel; or a flat buffer of C*Z*Y*X bytes (see init_volume for column_major).\n"
			"frame -- zero-based time frame.\n"
			"buffer -- 'original' or 'processed'.")

		.def("set_transfer_function", &PyViewer::setTransferFunction,
			"channel"_a, "a"_a = 0.0f, "b"_a = 1.0f, "c"_a = 0.0f, "min_val"_a = 0.0f, "max_val"_a = 1.0f,
			"color"_a = std::array<float, 3>{1.0f, 1.0f, 1.0f}, "alpha"_a = 1.0f, "buffer"_a = "original",
			"Set how one channel's intensities are displayed.\n\n"
			"channel -- zero-based channel.\n"
			"a, b, c -- the quadratic a*x^2 + b*x + c applied to the intensity x in [0, 1].\n"
			"min_val, max_val -- intensities are clipped to this range (in [0, 1]) first.\n"
			"color -- (r, g, b) in [0, 1].\n"
			"alpha -- opacity multiplier; 0 hides the channel.\n"
			"buffer -- 'original' or 'processed'.")

		.def("set_frame", &PyViewer::setFrame, "frame"_a, "Show the given zero-based time frame.")

		.def("set_camera", &PyViewer::setCamera, "eye"_a, "look"_a, "up"_a,
			"Place the camera: eye position, the point it looks at, and its up direction,\n"
			"each (x, y, z) in world units. The volume is centered on the origin and its\n"
			"longest side spans [-1, 1]; the default camera is at (0, 0, -3) looking at the\n"
			"origin with up (0, 1, 0).")

		.def("reset_view", &PyViewer::resetView, "Restore the default camera and world rotation.")

		.def("set_world_rotation", &PyViewer::setWorldRotation, "matrix"_a,
			"Replace the rotation of the scene.\n\n"
			"matrix -- a 4x4 (or 3x3) matrix as a nested sequence / array indexed\n"
			"    matrix[row][column], or flat in ROW-MAJOR order (16 or 9 numbers). It\n"
			"    transforms column vectors, p' = M @ p, exactly like a NumPy matrix, and\n"
			"    composes right to left. The default orientation is a rotation of pi about z.")

		.def("get_world_rotation", &PyViewer::getWorldRotation,
			"The current scene rotation as four rows of four numbers (see set_world_rotation).")

		.def("rotate_world", &PyViewer::rotateWorld, "rx"_a = 0.0f, "ry"_a = 0.0f, "rz"_a = 0.0f,
			"Rotate the scene about the fixed view axes by the given angles in radians:\n"
			"new = Rz(rz) @ Ry(ry) @ Rx(rx) @ current (x first, then y, then z).")

		.def("set_clip_planes", &PyViewer::setClipPlanes, "front"_a, "back"_a,
			"Keep only the part of the volume whose depth lies between front and back.\n"
			"Depth is measured along the viewing direction from the center of the volume,\n"
			"negative toward the camera; the default (-1.75, 1.75) keeps all of it.")

		.def("set_lighting", &PyViewer::setLighting, "on"_a, "buffer"_a = "original",
			"Turn gradient-based surface lighting of the volume on or off.")
		.def("set_attenuation", &PyViewer::setAttenuation, "on"_a, "buffer"_a = "original",
			"Turn depth attenuation of the volume on or off.")

		.def("set_background_color", &PyViewer::setBackgroundColor, "r"_a, "g"_a, "b"_a,
			"Set the background color, each component in [0, 1].")
		.def("set_viewport_size", &PyViewer::setViewportSize, "width"_a, "height"_a,
			"Resize the viewport (pixels, before dpi_scale).")
		.def("set_dpi_scale", &PyViewer::setDpiScale, "scale"_a,
			"Set the percentage by which rendered frames are reduced: 100 renders at the\n"
			"viewport size, 200 at half the width and height (a quarter of the pixels).")

		.def("add_polygon", &PyViewer::addPolygon,
			"index"_a, "frame"_a, "faces"_a, "verts"_a, "normals"_a, "color"_a, "label"_a = "",
			"Add a triangle mesh to one time frame. Needs init_volume() first.\n\n"
			"index -- unique identifier of the polygon.\n"
			"frame -- zero-based time frame it belongs to.\n"
			"faces -- (F, 3) zero-based vertex indices, one triangle per row.\n"
			"verts -- (V, 3) positions (x, y, z) in voxel coordinates: (0, 0, 0) is the\n"
			"    outer corner of the first voxel, dims the opposite corner of the volume,\n"
			"    and the center of voxel (i, j, k) is (i + 0.5, j + 0.5, k + 0.5).\n"
			"normals -- (V, 3) one normal per vertex.\n"
			"color -- (r, g, b) in [0, 1].\n"
			"label -- text shown beside the polygon when labels are on.\n\n"
			"faces, verts and normals may be C-contiguous numeric arrays, nested sequences\n"
			"or flat sequences of 3*N numbers. Polygons start out as wireframes; see\n"
			"set_polygon_wireframe().")
		.def("delete_all_polygons", &PyViewer::deleteAllPolygons, "Remove every polygon.")
		.def("set_polygon_wireframe", &PyViewer::setPolygonWireframe, "on"_a,
			"Draw the existing polygons as wireframes (True) or filled surfaces (False).")
		.def("set_polygon_lighting", &PyViewer::setPolygonLighting, "on"_a,
			"Turn lighting of the existing polygons on or off.")

		.def("show_labels", &PyViewer::showLabels, "on"_a, "Show or hide polygon labels.")
		.def("show_scale_bar", &PyViewer::showScaleBar, "on"_a, "Show or hide the scale bar.")
		.def("show_frame_number", &PyViewer::showFrameNumber, "on"_a, "Show or hide the frame number.")
		.def("show_widget", &PyViewer::showWidget, "on"_a, "Show or hide the orientation widget.")

		.def("render", &PyViewer::render,
			"Render one frame offscreen and wait until the GPU has finished it (the frame\n"
			"is read back and discarded), so that timing this call measures real GPU work.")
		.def("capture", &PyViewer::capture,
			"Render one frame and return it as a new (H, W, 4) uint8 NumPy array of RGBA\n"
			"pixels, top row first, alpha always 255. (W, H) is capture_size. The array\n"
			"owns its memory. Requires NumPy; see capture_bytes().")
		.def("capture_bytes", &PyViewer::captureBytes,
			"Render one frame and return its RGBA pixels as bytes: capture_size[0] *\n"
			"capture_size[1] * 4 of them, top row first, alpha always 255. Needs no NumPy.")
		.def("save_png", &PyViewer::savePng, "path"_a,
			nb::sig("def save_png(self, path: str | os.PathLike) -> None"),
			"Render one frame and write it to the given path as an RGBA PNG.")

		.def("close", &PyViewer::close,
			"Release the renderer and every GPU resource. Safe to call more than once.")
		.def("__enter__", [](nb::handle self) { return self; })
		.def("__exit__", [](PyViewer& self, nb::args) { self.close(); });
}
