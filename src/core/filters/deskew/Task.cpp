/*
    Scan Tailor - Interactive post-processing tool for scanned pages.
    Copyright (C)  Joseph Artsimovich <joseph.artsimovich@gmail.com>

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

#include "Task.h"
#include <stdexcept>
#include "Filter.h"
#include "OptionsWidget.h"
#include "Settings.h"
#include "Params.h"
#include "Dependencies.h"
#include "TaskStatus.h"
#include "DebugImages.h"
#include "filters/select_content/Task.h"
#include "FilterUiInterface.h"
#include "ImageView.h"
#include "FilterData.h"
#include "Dpi.h"
#include "Dpm.h"
#include "ImageTransformation.h"
#include "BlackOnWhiteEstimator.h"
#include "settings/globalstaticsettings.h"
#include "imageproc/BinaryImage.h"
#include "imageproc/BWColor.h"
#include "imageproc/OrthogonalRotation.h"
#include "imageproc/SkewFinder.h"
#include "imageproc/RasterOp.h"
#include "imageproc/ReduceThreshold.h"
#include "imageproc/UpscaleIntegerTimes.h"
#include "imageproc/SeedFill.h"
#include "imageproc/Connectivity.h"
#include "imageproc/Morphology.h"
#include <QImage>
#include <QSize>
#include <QPoint>
#include <QRect>
#include <QPolygonF>
#include <QTransform>
#include <vector>
#include <memory>
#include <algorithm>
#include <assert.h>
#include <stddef.h>

#include "CommandLine.h"

namespace deskew
{

using namespace imageproc;

class Task::UiUpdater : public FilterResult
{
public:
    UiUpdater(IntrusivePtr<Filter> const& filter,
              std::unique_ptr<DebugImages> const& dbg_img,
              QImage const& image, PageId const& page_id,
              ImageTransformation const& xform,
              OptionsWidget::UiData const& ui_data,
              bool batch_processing);

    virtual void updateUI(FilterUiInterface* ui);

    virtual IntrusivePtr<AbstractFilter> filter()
    {
        return m_ptrFilter;
    }
private:
    IntrusivePtr<Filter> m_ptrFilter;
    std::unique_ptr<DebugImages> const& m_ptrDbg;
    QImage m_image;
    QImage m_downscaledImage;
    PageId m_pageId;
    ImageTransformation m_xform;
    OptionsWidget::UiData m_uiData;
    bool m_batchProcessing;
};

Task::Task(IntrusivePtr<Filter> const& filter,
           IntrusivePtr<Settings> const& settings,
           IntrusivePtr<select_content::Task> const& next_task,
           PageId const& page_id, bool const batch_processing, bool const debug)
    :   m_ptrFilter(filter),
        m_ptrSettings(settings),
        m_ptrNextTask(next_task),
        m_pageId(page_id),
        m_batchProcessing(batch_processing)
{
    if (debug) {
        m_ptrDbg.reset(new DebugImages);
    }
}

Task::~Task()
{
}

FilterResultPtr
Task::process(TaskStatus const& status, FilterData const& data)
{
    status.throwIfCancelled();

    Dependencies const deps(data.xform().preCropArea(), data.xform().preRotation());

    OptionsWidget::UiData ui_data;
    ui_data.setDependencies(deps);

    CommandLine const& cli = CommandLine::get();

    std::unique_ptr<Params> params(m_ptrSettings->getPageParams(m_pageId));

    bool black_on_white = true;
    bool stored_black_on_white = true;
    bool const has_stored = m_ptrSettings->getBlackOnWhite(m_pageId, &stored_black_on_white);
    // An automatic angle that came from an image with the other polarity is not correct, so the task finds it again.
    bool polarity_changed = false;
    if (GlobalStaticSettings::m_blackOnWhiteDetection) {
        bool const deps_changed = !params.get() || !deps.matches(params->dependencies());
        black_on_white = stored_black_on_white;
        if (deps_changed || !has_stored) {
            try {
                black_on_white = BlackOnWhiteEstimator::isBlackOnWhite(
                                     data.grayImage(), data.xform(), status, m_ptrDbg.get()
                                 );
            } catch (std::invalid_argument const&) {
                // An empty page area has nothing to measure, and the worker threads must not get this exception.
                black_on_white = true;
            }
            m_ptrSettings->setBlackOnWhite(m_pageId, black_on_white);
            polarity_changed = !has_stored && !black_on_white;
        }
    } else if (has_stored && !stored_black_on_white) {
        // Without a stored result, the next detection runs again when the user turns the detection on.
        m_ptrSettings->clearBlackOnWhite(m_pageId);
        polarity_changed = true;
    }
    if (polarity_changed && params.get() && params->mode() == AutoManualMode::MODE_AUTO) {
        params.reset();
    }

    FilterData next_data(data, data.xform());
    next_data.setBlackOnWhite(black_on_white);

    if (params.get()) {
        bool not_match = !deps.matches(params->dependencies());
        if (not_match) {
            // most probably param was copied to new page via apply to...
            if (params->mode() == AutoManualMode::MODE_AUTO) {
                params.reset(); // find new angle for new deps
            } else {
                // Keep angle and mode with new deps
                params.reset(new Params(params->deskewAngle(), deps, params->mode()));
                m_ptrSettings->setPageParams(m_pageId, *params.get());
                not_match = false;
            }
        }
        if (!not_match) {
            ui_data.setEffectiveDeskewAngle(params->deskewAngle());
            ui_data.setMode(params->mode());

            Params new_params(
                ui_data.effectiveDeskewAngle(), deps, ui_data.mode()
            );
            new_params.computeDeviation(m_ptrSettings->avg());
            m_ptrSettings->setPageParams(m_pageId, new_params);
        }
    }

    bool need_reprocess(!params.get());
    if (!need_reprocess) {
        Params p(*params.get());
        Params::Regenerate val = p.getForceReprocess();
        need_reprocess = val & Params::RegeneratePage;
        if (need_reprocess && !m_ptrNextTask) {
            val = (Params::Regenerate)(val & ~Params::RegeneratePage);
            p.setForceReprocess(val);
            m_ptrSettings->setPageParams(m_pageId, p);
        }
    }

    if (need_reprocess) {
        QRectF const image_area(
            data.xform().transformBack().mapRect(data.xform().resultingRect())
        );
        QRect const bounded_image_area(
            image_area.toRect().intersected(data.origImage().rect())
        );

        status.throwIfCancelled();

        if (bounded_image_area.isValid()) {
            BinaryImage rotated_image(
                orthogonalRotation(
                    BinaryImage(
                        next_data.grayImageBlackOnWhite(), bounded_image_area,
                        next_data.bwThresholdBlackOnWhite()
                    ),
                    data.xform().preRotation().toDegrees()
                )
            );
            if (m_ptrDbg.get()) {
                m_ptrDbg->add(rotated_image, "bw_rotated");
            }

            QSize const unrotated_dpm(Dpm(data.origImage()).toSize());
            Dpm const rotated_dpm(
                data.xform().preRotation().rotate(unrotated_dpm)
            );
            cleanup(status, rotated_image, Dpi(rotated_dpm));
            if (m_ptrDbg.get()) {
                m_ptrDbg->add(rotated_image, "after_cleanup");
            }

            status.throwIfCancelled();

            SkewFinder skew_finder;
            skew_finder.setResolutionRatio(
                (double)rotated_dpm.horizontal() / rotated_dpm.vertical()
            );
            Skew const skew(skew_finder.findSkew(rotated_image));
            //std::cout << "deskew: SkewFinder" << std::endl;

            if (skew.confidence() >= skew.GOOD_CONFIDENCE) {
                ui_data.setEffectiveDeskewAngle(-skew.angle());
            } else {
                ui_data.setEffectiveDeskewAngle(0);
            }
            ui_data.setMode(MODE_AUTO);

            Params new_params(
                ui_data.effectiveDeskewAngle(), deps, ui_data.mode()
            );
            new_params.computeDeviation(m_ptrSettings->avg());
            m_ptrSettings->setPageParams(m_pageId, new_params);

            status.throwIfCancelled();
        }
    }

    ImageTransformation new_xform(data.xform());
    new_xform.setPostRotation(ui_data.effectiveDeskewAngle());

    if (m_ptrNextTask) {
        return m_ptrNextTask->process(status, FilterData(next_data, new_xform));
    } else {
        return FilterResultPtr(
                   new UiUpdater(
                       m_ptrFilter, m_ptrDbg, data.origImage(),
                       m_pageId, new_xform, ui_data, m_batchProcessing
                   )
               );
    }
}

void
Task::cleanup(TaskStatus const& status, BinaryImage& image, Dpi const& dpi)
{
    // We don't have to clean up every piece of garbage.
    // The only concern are the horizontal shadows, which we remove here.

    Dpi reduced_dpi(dpi);
    BinaryImage reduced_image;

    {
        ReduceThreshold reductor(image);
        while (reduced_dpi.horizontal() >= 200 && reduced_dpi.vertical() >= 200) {
            reductor.reduce(2);
            reduced_dpi = Dpi(
                              reduced_dpi.horizontal() / 2,
                              reduced_dpi.vertical() / 2
                          );
        }
        reduced_image = reductor.image();
    }

    status.throwIfCancelled();

    QSize const brick(from150dpi(QSize(200, 14), reduced_dpi));
    BinaryImage opened(openBrick(reduced_image, brick, BLACK));
    reduced_image.release();

    status.throwIfCancelled();

    BinaryImage seed(upscaleIntegerTimes(opened, image.size(), WHITE));
    opened.release();

    status.throwIfCancelled();

    BinaryImage garbage(seedFill(seed, image, CONN8));
    seed.release();

    status.throwIfCancelled();

    rasterOp<RopSubtract<RopDst, RopSrc> >(image, garbage);
}

int
Task::from150dpi(int size, int target_dpi)
{
    int const new_size = (size * target_dpi + 75) / 150;
    if (new_size < 1) {
        return 1;
    }
    return new_size;
}

QSize
Task::from150dpi(QSize const& size, Dpi const& target_dpi)
{
    int const width = from150dpi(size.width(), target_dpi.horizontal());
    int const height = from150dpi(size.height(), target_dpi.vertical());
    return QSize(width, height);
}

/*============================ Task::UiUpdater ==========================*/

Task::UiUpdater::UiUpdater(
    IntrusivePtr<Filter> const& filter,
    std::unique_ptr<DebugImages> const& dbg_img,
    QImage const& image, PageId const& page_id,
    ImageTransformation const& xform,
    OptionsWidget::UiData const& ui_data,
    bool const batch_processing)
    :   m_ptrFilter(filter),
        m_ptrDbg(dbg_img),
        m_image(image),
        m_downscaledImage(ImageView::createDownscaledImage(image)),
        m_pageId(page_id),
        m_xform(xform),
        m_uiData(ui_data),
        m_batchProcessing(batch_processing)
{
}

void
Task::UiUpdater::updateUI(FilterUiInterface* ui)
{
    // This function is executed from the GUI thread.

    OptionsWidget* const opt_widget = m_ptrFilter->optionsWidget();
    if (!m_batchProcessing) {
        opt_widget->postUpdateUI(m_uiData);
    }
    ui->setOptionsWidget(opt_widget, ui->KEEP_OWNERSHIP);

    ui->invalidateThumbnail(m_pageId);

    if (m_batchProcessing) {
        return;
    }

    ImageView* view = new ImageView(m_image, m_downscaledImage, m_xform);
    ui->setImageWidget(view, ui->TRANSFER_OWNERSHIP, m_ptrDbg.get());

    QObject::connect(
        view, SIGNAL(manualDeskewAngleSet(double)),
        opt_widget, SLOT(manualDeskewAngleSetExternally(double))
    );
    QObject::connect(
        opt_widget, SIGNAL(manualDeskewAngleSet(double)),
        view, SLOT(manualDeskewAngleSetExternally(double))
    );
}

} // namespace deskew

