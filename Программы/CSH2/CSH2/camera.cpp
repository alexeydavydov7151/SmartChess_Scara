#include "camera.h"

#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {

using Microsoft::WRL::ComPtr;
constexpr DWORD videoStream = static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM);

ComPtr<IMFMediaSource> openCamera() {
    ComPtr<IMFAttributes> attributes;
    IMFActivate** devices = nullptr;
    UINT32 count = 0;
    ComPtr<IMFMediaSource> source;
    if (SUCCEEDED(MFCreateAttributes(&attributes, 1)) &&
        SUCCEEDED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) &&
        SUCCEEDED(MFEnumDeviceSources(attributes.Get(), &devices, &count))) {
        if (count != 0) {
            devices[0]->ActivateObject(IID_PPV_ARGS(source.GetAddressOf()));
        }
        for (UINT32 i = 0; i < count; ++i) {
            devices[i]->Release();
        }
    }
    CoTaskMemFree(devices);
    return source;
}

Photo centerSquare(const BYTE* topRow, LONG stride, UINT32 width, UINT32 height) {
    const UINT32 side = std::min(width, height);
    const auto topOffset = static_cast<std::ptrdiff_t>((height - side) / 2) * stride;
    const auto leftOffset = ((width - side) / 2) * 4;
    return photoFromBgra(topRow + topOffset + leftOffset, stride, side, side);
}

std::optional<Photo> copyFrame(IMFSample* sample, IMFMediaType* format) {
    UINT32 width = 0;
    UINT32 height = 0;
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFGetAttributeSize(format, MF_MT_FRAME_SIZE, &width, &height)) ||
        width < 32 || height < 32 || width > 8192 || height > 8192 ||
        FAILED(sample->ConvertToContiguousBuffer(&buffer))) {
        return std::nullopt;
    }

    BYTE* pixels = nullptr;
    LONG stride = 0;
    ComPtr<IMF2DBuffer> surface;
    if (SUCCEEDED(buffer.As(&surface)) && SUCCEEDED(surface->Lock2D(&pixels, &stride))) {
        auto photo = centerSquare(pixels, stride, width, height);
        surface->Unlock2D();
        return photo;
    }

    UINT32 defaultStride = 0;
    if (SUCCEEDED(format->GetUINT32(MF_MT_DEFAULT_STRIDE, &defaultStride))) {
        stride = static_cast<LONG>(defaultStride);
    } else if (FAILED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, width, &stride))) {
        return std::nullopt;
    }

    DWORD length = 0;
    if (FAILED(buffer->Lock(&pixels, nullptr, &length))) {
        return std::nullopt;
    }
    std::optional<Photo> photo;
    const auto rowBytes = std::abs(static_cast<long long>(stride));
    if (rowBytes >= width * 4 && rowBytes * (height - 1) + width * 4 <= length) {
        const BYTE* topRow = stride < 0 ? pixels + rowBytes * (height - 1) : pixels;
        photo = centerSquare(topRow, stride, width, height);
    }
    buffer->Unlock();
    return photo;
}

std::optional<Photo> readCamera(IMFMediaSource* source) {
    ComPtr<IMFAttributes> options;
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFMediaType> rgb;
    if (FAILED(MFCreateAttributes(&options, 1)) ||
        FAILED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) ||
        FAILED(MFCreateSourceReaderFromMediaSource(source, options.Get(), &reader)) ||
        FAILED(MFCreateMediaType(&rgb)) || FAILED(rgb->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) ||
        FAILED(rgb->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) ||
        FAILED(reader->SetCurrentMediaType(videoStream, nullptr, rgb.Get()))) {
        return std::nullopt;
    }

    ComPtr<IMFSample> frame;
    int received = 0;
    for (int attempt = 0; attempt < 16 && received < 4; ++attempt) {
        DWORD flags = 0;
        ComPtr<IMFSample> sample;
        if (FAILED(reader->ReadSample(videoStream, 0, nullptr, &flags, nullptr, &sample)) ||
            (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            break;
        }
        if (sample) {
            frame = std::move(sample);
            ++received;
        }
    }

    ComPtr<IMFMediaType> format;
    if (!frame || FAILED(reader->GetCurrentMediaType(videoStream, &format))) {
        return std::nullopt;
    }
    return copyFrame(frame.Get(), format.Get());
}

CameraFrame getFrame() {
    auto camera = openCamera();
    if (!camera) {
        return {{}, L"Камера недоступна. Проверьте подключение и доступ к ней в Windows."};
    }
    auto photo = readCamera(camera.Get());
    camera->Shutdown();
    if (!photo) {
        return {{}, L"Камера открылась, но кадр получить не удалось."};
    }
    return {std::move(photo), {}};
}

}  // namespace

CameraFrame captureCameraFrame() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        return {{}, L"Windows не смогла запустить захват с камеры."};
    }
    CameraFrame frame{{}, L"Не удалось запустить Windows Media Foundation."};
    if (SUCCEEDED(MFStartup(MF_VERSION))) {
        frame = getFrame();
        MFShutdown();
    }
    CoUninitialize();
    return frame;
}
