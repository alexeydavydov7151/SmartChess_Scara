#include "photo_board.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using Microsoft::WRL::ComPtr;
constexpr unsigned int channels = 3;

std::optional<Photo> decodePhoto(const wchar_t* filename) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->CreateDecoderFromFilename(filename, nullptr, GENERIC_READ,
                                                  WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
                                     nullptr, 0, WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }

    Photo photo{};
    if (FAILED(converter->GetSize(&photo.width, &photo.height)) ||
        photo.width < 32 || photo.height < 32 || photo.width > 8192 || photo.height > 8192) {
        return std::nullopt;
    }
    const unsigned int stride = photo.width * channels;
    const unsigned int bytes = stride * photo.height;
    photo.pixels.resize(bytes);
    if (FAILED(converter->CopyPixels(nullptr, stride, bytes, photo.pixels.data()))) {
        return std::nullopt;
    }
    return photo;
}

bool sameSize(const Photo& left, const Photo& right) {
    return left.width == right.width && left.height == right.height;
}

// Compare the center of each square to the same area on the empty board.
double difference(const Photo& emptyBoard, const Photo& current, int row, int col) {
    const unsigned int left = current.width * (4 * col + 1) / (4 * boardSize);
    const unsigned int right = current.width * (4 * col + 3) / (4 * boardSize);
    const unsigned int top = current.height * (4 * row + 1) / (4 * boardSize);
    const unsigned int bottom = current.height * (4 * row + 3) / (4 * boardSize);
    double sum = 0;
    for (unsigned int y = top; y < bottom; ++y) {
        for (unsigned int x = left; x < right; ++x) {
            const unsigned int pixel = (y * current.width + x) * channels;
            for (unsigned int channel = 0; channel < channels; ++channel) {
                sum += std::abs(current.pixels[pixel + channel] - emptyBoard.pixels[pixel + channel]);
            }
        }
    }
    return sum / ((right - left) * (bottom - top) * channels);
}

}  // namespace

Photo photoFromBgra(const unsigned char* topRow, std::ptrdiff_t stride,
                    unsigned int width, unsigned int height) {
    Photo photo{width, height, std::vector<unsigned char>(width * height * channels)};
    for (unsigned int row = 0; row < height; ++row) {
        const auto source = topRow + static_cast<std::ptrdiff_t>(row) * stride;
        auto destination = photo.pixels.data() + row * width * channels;
        for (unsigned int col = 0; col < width; ++col) {
            std::copy_n(source + col * 4, channels, destination + col * channels);
        }
    }
    return photo;
}

std::optional<Photo> loadPhoto(const wchar_t* filename) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
        return std::nullopt;
    }
    auto photo = decodePhoto(filename);
    CoUninitialize();
    return photo;
}

std::optional<PhotoCalibration> calibratePhoto(Photo emptyBoard, const Photo& startingBoard) {
    if (!sameSize(emptyBoard, startingBoard)) {
        return std::nullopt;
    }
    const Occupancy known = occupiedCells(initialPosition().board);
    double largestEmpty = 0;
    double smallestOccupied = 255;
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            if ((row + col) % 2 == 0) {
                continue;
            }
            const double score = difference(emptyBoard, startingBoard, row, col);
            if (known[row][col]) {
                smallestOccupied = std::min(smallestOccupied, score);
            } else {
                largestEmpty = std::max(largestEmpty, score);
            }
        }
    }
    if (smallestOccupied <= largestEmpty) {
        return std::nullopt;
    }
    return PhotoCalibration{std::move(emptyBoard), (largestEmpty + smallestOccupied) / 2,
                            (smallestOccupied - largestEmpty) / 4};
}

std::optional<Occupancy> measurePhoto(const PhotoCalibration& calibration, const Photo& photo) {
    if (!sameSize(calibration.emptyBoard, photo)) {
        return std::nullopt;
    }

    Occupancy occupied{};
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            if ((row + col) % 2 == 0) {
                continue;
            }
            const double score = difference(calibration.emptyBoard, photo, row, col);
            if (std::abs(score - calibration.threshold) <= calibration.margin) {
                return std::nullopt;
            }
            occupied[row][col] = score > calibration.threshold;
        }
    }
    return occupied;
}
