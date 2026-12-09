#pragma once

#include "machine/images.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace machine
{
class OverlayRegistry
{
public:
    using OnChangeFn = void (*)(const OverlayRegistry&, void*);
    using AfterRestoreFn = void (*)();

    struct SlotHooks
    {
        void (*on_activate)(std::uint32_t image_index, bool reset_mutable) = nullptr;
        void (*on_forget)(std::uint32_t image_index) = nullptr;
        void (*on_forget_all)() = nullptr;
    };

    static constexpr std::uint32_t kNoExecImage = std::numeric_limits<std::uint32_t>::max();

    struct InstalledImageRecord
    {
        std::uint32_t index = 0;
        std::uint32_t first_word = 0;
    };

    explicit OverlayRegistry(std::span<const ProgramImage> images);
    ~OverlayRegistry();
    OverlayRegistry(const OverlayRegistry&) = delete;
    OverlayRegistry& operator=(const OverlayRegistry&) = delete;
    OverlayRegistry(OverlayRegistry&&) = delete;
    OverlayRegistry& operator=(OverlayRegistry&&) = delete;

    [[nodiscard]] static const OverlayRegistry* Active() noexcept;
    [[nodiscard]] std::string FormatUnboundCall(std::uint32_t address, const char* name) const;

    [[nodiscard]] std::span<const ProgramImage> All() const { return m_images; }

    [[nodiscard]] std::optional<std::uint32_t> ImageIndex(const ProgramImage& image) const;

    void SetIdentity(std::size_t index, std::uint32_t destination, std::uint32_t first_word);
    [[nodiscard]] const ProgramImage* Find(std::uint32_t destination,
                                           std::uint32_t first_word) const;
    [[nodiscard]] const ProgramImage* FindProgram(std::uint32_t first_word,
                                                  std::uint32_t entry) const;
    [[nodiscard]] const ProgramImage* Named(const char* name) const;
    void Activate(const ProgramImage& image, bool reset_mutable = true);
    void ForgetOverlapping(std::uint32_t begin, std::uint32_t end);
    void ForgetAll();
    [[nodiscard]] const ImageFunction* FunctionAt(std::uint32_t address) const;
    const ImageFunction* InstalledFunctionCovering(std::uint32_t address,
                                                   const ProgramImage** image) const;
    [[nodiscard]] bool IsInstalled(const ProgramImage& image) const;

    [[nodiscard]] std::span<const ProgramImage* const> Installed() const { return m_installed; }

    void SetActiveExecImage(std::optional<std::uint32_t> index) { m_active_exec_image = index; }

    [[nodiscard]] std::optional<std::uint32_t> ActiveExecImage() const
    {
        return m_active_exec_image;
    }

    void SetPendingTransferImage(std::optional<std::uint32_t> index)
    {
        m_pending_transfer_image = index;
    }

    [[nodiscard]] std::optional<std::uint32_t> PendingTransferImage() const
    {
        return m_pending_transfer_image;
    }

    [[nodiscard]] bool CanSnapshot() const
    {
        return !m_active_exec_image.has_value() && !m_pending_transfer_image.has_value();
    }

    [[nodiscard]] std::vector<std::uint8_t> SerializeImagesChunk() const;
    [[nodiscard]] bool ValidateImagesChunk(std::span<const std::uint8_t> data,
                                           std::vector<InstalledImageRecord>& out_records) const;
    void RestoreInstalledImages(std::span<const InstalledImageRecord> records);

    void SetOnChange(OnChangeFn on_change, void* user = nullptr)
    {
        m_on_change = on_change;
        m_on_change_user = user;
    }

    void NotifyChanged() const
    {
        if (m_on_change != nullptr)
        {
            m_on_change(*this, m_on_change_user);
        }
    }

    void SetAfterRestore(AfterRestoreFn after_restore) { m_after_restore = after_restore; }

    void SetSlotHooks(SlotHooks hooks) { m_slot_hooks = hooks; }

    [[nodiscard]] std::vector<const ImageFunction*> MissingBodies() const;

private:
    template <typename Pred> [[nodiscard]] const ProgramImage* FindImage(Pred&& pred) const
    {
        for (const ProgramImage& image : m_images)
        {
            if (pred(image))
            {
                return &image;
            }
        }
        return nullptr;
    }

    void Forget(const ProgramImage& image);

    std::vector<ProgramImage> m_images;
    std::vector<const ProgramImage*> m_installed;
    std::vector<std::vector<std::uint8_t>> m_initial_mutable;
    std::vector<std::pair<const ImageFunction*, const ProgramImage*>> m_by_address;
    std::optional<std::uint32_t> m_active_exec_image;
    std::optional<std::uint32_t> m_pending_transfer_image;
    OnChangeFn m_on_change = nullptr;
    void* m_on_change_user = nullptr;
    AfterRestoreFn m_after_restore = nullptr;
    SlotHooks m_slot_hooks{};
    const OverlayRegistry* m_prev_active = nullptr;
};

[[nodiscard]] std::string FormatUnboundCall(const OverlayRegistry* registry, std::uint32_t address,
                                            const char* name);

} // namespace machine
