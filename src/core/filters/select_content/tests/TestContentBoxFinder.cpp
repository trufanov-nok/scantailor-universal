/*
    Scan Tailor - Interactive post-processing tool for scanned pages.

    This program is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation, either version 3 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#include "ContentBoxFinder.h"
#include "Dpi.h"
#include "FilterData.h"
#include "ImageTransformation.h"
#include "OrthogonalRotation.h"
#include "TaskStatus.h"
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <QString>
#include <QTransform>
#include <cmath>
#include <boost/test/unit_test.hpp>

namespace select_content
{

namespace tests
{

namespace
{

class NoCancelStatus : public TaskStatus
{
public:
    void cancel() override {}

    bool isCancelled() const override { return false; }

    void throwIfCancelled() const override {}
};

// ContentBoxFinder sees these rows of blocks as lines of words.
void drawTextBlock(QPainter& painter, QRect const& area, QTransform const& to_image = QTransform())
{
    for (int y = area.top(); y + 24 <= area.bottom(); y += 48) {
        for (int x = area.left(); x + 60 <= area.right(); x += 80) {
            painter.fillRect(to_image.mapRect(QRectF(x, y, 60, 24)), Qt::black);
        }
    }
}

QImage makeImage(QSize const& size, int const horizontal_dpi, int const vertical_dpi)
{
    QImage image(size, QImage::Format_RGB32);
    image.fill(Qt::white);
    image.setDotsPerMeterX(qRound(horizontal_dpi / 0.0254));
    image.setDotsPerMeterY(qRound(vertical_dpi / 0.0254));
    return image;
}

QRect scaledVertically(QRect const& rect, int const factor)
{
    return QRect(rect.left(), rect.top() * factor, rect.width(), rect.height() * factor);
}

void checkContentBox(QRectF const& content_box, QRect const& text)
{
    BOOST_TEST_MESSAGE(
        "content box: " << content_box.left() << "," << content_box.top()
        << " - " << content_box.right() << "," << content_box.bottom()
    );
    BOOST_REQUIRE(!content_box.isEmpty());
    BOOST_CHECK_LE(std::abs(content_box.left() - text.left()), 40);
    BOOST_CHECK_LE(std::abs(content_box.top() - text.top()), 40);
    BOOST_CHECK_LE(std::abs(content_box.right() - text.right()), 40);
    BOOST_CHECK_LE(std::abs(content_box.bottom() - text.bottom()), 40);
}

} // anonymous namespace

BOOST_AUTO_TEST_SUITE(ContentBoxFinderTestSuite);

BOOST_AUTO_TEST_CASE(content_right_of_page_box_is_masked)
{
    QImage image(makeImage(QSize(2400, 2400), 300, 300));
    QRect const page_rect(600, 400, 1000, 1400);
    QRect const text(700, 600, 800, 900);
    // A strip of the next page, to the right of the page box and level with the text.
    QRect const outside(1700, 700, 400, 600);
    {
        QPainter painter(&image);
        drawTextBlock(painter, text);
        drawTextBlock(painter, outside);
    }

    FilterData const data(QString(), image);
    checkContentBox(
        ContentBoxFinder::findContentBox(NoCancelStatus(), data, QRectF(page_rect)), text
    );
}

BOOST_AUTO_TEST_CASE(page_box_with_different_dpi_per_axis)
{
    // At 300x600 DPI, the image transformation scales the image to 300x300 DPI, so the page box is in these units.
    QImage image(makeImage(QSize(2400, 4800), 300, 600));
    QRect const page_rect(600, 400, 1000, 1400);
    QRect const text(700, 600, 800, 900);
    // A block below the page box, under the text.
    QRect const outside(700, 1900, 800, 250);
    {
        QPainter painter(&image);
        drawTextBlock(painter, scaledVertically(text, 2));
        drawTextBlock(painter, scaledVertically(outside, 2));
    }

    FilterData const data(QString(), image);
    checkContentBox(
        ContentBoxFinder::findContentBox(NoCancelStatus(), data, QRectF(page_rect)), text
    );
}

BOOST_AUTO_TEST_CASE(page_box_on_rotated_image)
{
    QImage image(makeImage(QSize(3000, 2400), 300, 300));
    OrthogonalRotation rotation;
    rotation.nextClockwiseDirection();
    ImageTransformation xform(QRectF(image.rect()), Dpi(300, 300));
    xform.setPreRotation(rotation);
    // The page box and the blocks are in the coordinates of the rotated image, which is 2400x3000.
    QRect const page_rect(600, 700, 1000, 1400);
    QRect const text(700, 900, 800, 900);
    QRect const outside_left(50, 1000, 400, 600);
    QRect const outside_right(1700, 1000, 400, 600);
    {
        QTransform const to_image(xform.transform().inverted());
        QPainter painter(&image);
        drawTextBlock(painter, text, to_image);
        drawTextBlock(painter, outside_left, to_image);
        drawTextBlock(painter, outside_right, to_image);
    }

    FilterData const data(FilterData(QString(), image), xform);
    checkContentBox(
        ContentBoxFinder::findContentBox(NoCancelStatus(), data, QRectF(page_rect)), text
    );
}

BOOST_AUTO_TEST_CASE(content_at_page_box_edge_is_kept)
{
    QImage image(makeImage(QSize(2400, 2400), 300, 300));
    QRect const page_rect(600, 400, 1000, 1400);
    // The last word of each line ends 1 pixel before the right edge of the page box.
    QRect const text(738, 600, 861, 900);
    {
        QPainter painter(&image);
        drawTextBlock(painter, text);
    }

    FilterData const data(QString(), image);
    checkContentBox(
        ContentBoxFinder::findContentBox(NoCancelStatus(), data, QRectF(page_rect)), text
    );
}

BOOST_AUTO_TEST_SUITE_END();

} // namespace tests

} // namespace select_content
