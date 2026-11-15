"""The intended use of an order, independent of the buyer's other roles."""
from enum import Enum


class OrderPurpose(str, Enum):
    CONSUMPTION = 'consumption'
    PRODUCTION = 'production'
    RESALE = 'resale'
