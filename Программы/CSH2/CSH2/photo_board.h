#ifndef PHOTO_BOARD_H
#define PHOTO_BOARD_H

#include "checkers.h"
#include <cstddef>

struct Photo {
    unsigned int width;
    unsigned int height;
    std::vector<unsigned char> pixels;
};

struct PhotoCalibration {
    Photo emptyBoard;
    double threshold;
    double margin;
};

std::optional<Photo> loadPhoto(const wchar_t* filename);
Photo photoFromBgra(const unsigned char* topRow, std::ptrdiff_t stride,
                    unsigned int width, unsigned int height);
std::optional<PhotoCalibration> calibratePhoto(Photo emptyBoard, const Photo& startingBoard);
std::optional<Occupancy> measurePhoto(const PhotoCalibration& calibration, const Photo& photo);

#endif
