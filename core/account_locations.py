"""Bank roster identity queries; native snapshots end before roster mutations."""
from native_acceleration import kernels
from read_observations import observed, observing


@observed
def _locations(bank):
    return kernels().account_locations(getattr(bank, '_attached_regions', []))


def region_for_account(bank, actor):
    regions = getattr(bank, '_attached_regions', [])
    native = kernels()
    if native is not None:
        if observing():
            index = _locations(bank)
            if index is not None:
                return index.find(actor)
        result = native.find_account_region(regions, actor)
        if result is not NotImplemented:
            return result
    return next((region for region in regions
                 if any(person is actor for person in getattr(region, 'agents', []))), None)
